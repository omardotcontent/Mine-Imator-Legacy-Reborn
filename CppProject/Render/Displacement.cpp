#include "Displacement.hpp"

#include "Asset/Sprite.hpp"
#include "Generated/Scripts.hpp"
#include "Render/TexturePage.hpp"
#include <QPair>
#include <QSet>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace CppProject
{
	extern void tl_ext_get_effective_pbr_disp(IntType tlId, IntType& outMode, IntType& outFaceMask);

	namespace
	{
		static constexpr IntType kMaxSourceTriangles = 200000;
		static constexpr size_t kMaxTotalCachedTriangles = 8000000;
		static constexpr int kMaxCacheEntries = 256;

		struct DispRenderState
		{
			IntType diffuseSpriteId = null_;
			IntType normalSpriteId = null_;
			float tileGridX = 1.0f;
			float tileGridY = 1.0f;
			BoolType isWater = false;
			BoolType isSky = false;
			BoolType isGround = false;
			IntType overrideDispMode = -1;
			RealType overridePomDepth = -1.0;
			IntType overrideDispRes = 0;
			IntType overrideFaceMask = 63;
			IntType currentTimelineId = null_;
		};

		struct DispCacheKey
		{
			IntType srcVbufId = 0;
			IntType normalSpriteId = 0;
			IntType mode = 0;
			IntType maxRes = 32;
			IntType depthKey = 0;
			IntType faceMask = 63;

			bool operator==(const DispCacheKey& o) const
			{
				return srcVbufId == o.srcVbufId && normalSpriteId == o.normalSpriteId &&
					mode == o.mode && maxRes == o.maxRes && depthKey == o.depthKey && faceMask == o.faceMask;
			}
		};

		inline uint qHash(const DispCacheKey& k, uint seed = 0)
		{
			uint h = ::qHash(k.srcVbufId, seed);
			h ^= ::qHash(k.normalSpriteId, seed) * 2654435761u;
			h ^= ::qHash(k.mode, seed) * 2246822519u;
			h ^= ::qHash(k.maxRes, seed) * 3266489917u;
			h ^= ::qHash(k.depthKey, seed) * 668265263u;
			h ^= ::qHash(k.faceMask, seed) * 374761393u;
			return h;
		}

		struct DispCacheEntry
		{
			VertexBuffer* vbuf = nullptr;
			size_t triCount = 0;
			size_t buildBudgetTris = 0;
			bool cappedAtBudget = false;
			IntType diffuseSpriteId = null_;
			IntType mode = 0;
			IntType maxRes = 32;
			IntType depthKey = 0;
			IntType faceMask = 63;
			float tileGridX = 1.0f;
			float tileGridY = 1.0f;
			uint64_t geomSig = 0;
			uint64_t lastUsedFrame = 0;
			bool noDisplacement = false;
		};

		struct PendingDeleteBuf
		{
			VertexBuffer* vbuf = nullptr;
			uint64_t deleteAfterFrame = 0;
		};

		DispRenderState g_state;
		uint64_t g_frameCounter = 1;
		QHash<DispCacheKey, DispCacheEntry> g_cache;
		QHash<IntType, bool> g_spriteHasHeight;
		QVector<PendingDeleteBuf> g_pendingDelete;

		bool g_frameBudgetActive = false;
		QSet<IntType> g_allowedTimelines;
		QHash<IntType, size_t> g_lastFrameTlTris;
		QHash<IntType, size_t> g_curFrameTlTris;
		QHash<QPair<IntType, IntType>, int8_t> g_frameDecision;
		size_t g_frameApprovedTris = 0;

		struct FVec3
		{
			float x = 0.0f, y = 0.0f, z = 0.0f;
			FVec3() = default;
			FVec3(float x_, float y_, float z_) : x(x_), y(y_), z(z_) {}
			FVec3 operator+(const FVec3& o) const { return FVec3(x + o.x, y + o.y, z + o.z); }
			FVec3 operator-(const FVec3& o) const { return FVec3(x - o.x, y - o.y, z - o.z); }
			FVec3 operator-() const { return FVec3(-x, -y, -z); }
			FVec3 operator*(float s) const { return FVec3(x * s, y * s, z * s); }
			float dot(const FVec3& o) const { return x * o.x + y * o.y + z * o.z; }
			float len2() const { return x * x + y * y + z * z; }
			float len() const { return std::sqrt(len2()); }
			FVec3 cross(const FVec3& o) const
			{
				return FVec3(y * o.z - z * o.y, z * o.x - x * o.z, x * o.y - y * o.x);
			}
			FVec3 normalized(const FVec3& fallback = FVec3(0.0f, 0.0f, 1.0f)) const
			{
				float l = len();
				if (l < 1e-7f || !std::isfinite(l))
					return fallback;
				float inv = 1.0f / l;
				return FVec3(x * inv, y * inv, z * inv);
			}
		};

		struct SpriteImgView
		{
			const QImage* img = nullptr;
			int rx = 0, ry = 0, rw = 0, rh = 0;
			bool isRgba8888 = false;
			bool valid() const { return img != nullptr && !img->isNull() && rw > 0 && rh > 0; }
		};

		SpriteImgView GetSpriteImageView(IntType spriteId)
		{
			SpriteImgView view;
			if (spriteId <= 0 || spriteId == null_)
				return view;
			Sprite* spr = FindSprite(spriteId);
			if (!spr || spr->frames.isEmpty())
				return view;
			Sprite::Frame* frm = spr->frames[0];
			if (!frm)
				return view;
			if (frm->pageLoc && frm->pageLoc->page && !frm->pageLoc->page->image.isNull())
			{
				view.img = &frm->pageLoc->page->image;
				view.rx = frm->pageLoc->rect.x();
				view.ry = frm->pageLoc->rect.y();
				view.rw = frm->pageLoc->rect.width();
				view.rh = frm->pageLoc->rect.height();
			}
			else if (!frm->image.isNull())
			{
				view.img = &frm->image;
				view.rx = 0;
				view.ry = 0;
				view.rw = frm->image.width();
				view.rh = frm->image.height();
			}
			if (view.img)
			{
				QImage::Format fmt = view.img->format();
				view.isRgba8888 = (fmt == QImage::Format_RGBA8888 || fmt == QImage::Format_RGBA8888_Premultiplied);
			}
			return view;
		}

		inline uint8_t ReadAlphaAtLocal(const SpriteImgView& v, int lx, int ly)
		{
			lx = std::clamp(lx, 0, v.rw - 1);
			ly = std::clamp(ly, 0, v.rh - 1);
			const int px = v.rx + lx;
			const int py = v.ry + ly;
			if (v.isRgba8888)
				return v.img->constScanLine(py)[px * 4 + 3];
			return (uint8_t)v.img->pixelColor(px, py).alpha();
		}

		bool SpriteHasHeightVariation(IntType spriteId, const SpriteImgView& normView)
		{
			auto it = g_spriteHasHeight.constFind(spriteId);
			if (it != g_spriteHasHeight.constEnd())
				return it.value();

			bool hasVar = false;
			if (normView.valid() && normView.rw > 1 && normView.rh > 1)
			{
				const uint8_t firstA = ReadAlphaAtLocal(normView, 0, 0);
				uint8_t minA = firstA;
				uint8_t maxA = firstA;
				for (int ly = 0; ly < normView.rh && !hasVar; ++ly)
				{
					if (normView.isRgba8888)
					{
						const uchar* row = normView.img->constScanLine(normView.ry + ly) + normView.rx * 4;
						for (int lx = 0; lx < normView.rw; ++lx)
						{
							const uint8_t a = row[lx * 4 + 3];
							if (a < minA) minA = a;
							if (a > maxA) maxA = a;
							if (maxA - minA >= 4)
							{
								hasVar = true;
								break;
							}
						}
					}
					else
					{
						for (int lx = 0; lx < normView.rw; ++lx)
						{
							const uint8_t a = ReadAlphaAtLocal(normView, lx, ly);
							if (a < minA) minA = a;
							if (a > maxA) maxA = a;
							if (maxA - minA >= 4)
							{
								hasVar = true;
								break;
							}
						}
					}
				}
			}
			g_spriteHasHeight.insert(spriteId, hasVar);
			return hasVar;
		}

		inline float WrapOrClampUV(float val, bool clampToTile, float lo, float hi)
		{
			if (clampToTile)
				return std::clamp(val, lo, hi);
			if (val < -0.0005f || val > 1.0005f)
			{
				val = val - std::floor(val);
				if (val < 0.0f) val += 1.0f;
			}
			return std::clamp(val, 0.0f, 1.0f);
		}

		inline uint8_t SampleBytePoint(const SpriteImgView& v, float uu, float vv, bool clampToTile, float uLo, float uHi, float vLo, float vHi)
		{
			if (!v.valid())
				return 255;
			uu = WrapOrClampUV(uu, clampToTile, uLo, uHi);
			vv = WrapOrClampUV(vv, clampToTile, vLo, vHi);
			int lx = std::clamp((int)std::floor(uu * (float)v.rw), 0, v.rw - 1);
			int ly = std::clamp((int)std::floor(vv * (float)v.rh), 0, v.rh - 1);
			return ReadAlphaAtLocal(v, lx, ly);
		}

		inline float SampleHeightBilinear(const SpriteImgView& v, float uu, float vv, bool clampToTile, float uLo, float uHi, float vLo, float vHi, int pxLo, int pxHi, int pyLo, int pyHi)
		{
			if (!v.valid())
				return 255.0f;
			uu = WrapOrClampUV(uu, clampToTile, uLo, uHi);
			vv = WrapOrClampUV(vv, clampToTile, vLo, vHi);
			float fx = uu * (float)v.rw - 0.5f;
			float fy = vv * (float)v.rh - 0.5f;
			int x0 = (int)std::floor(fx);
			int y0 = (int)std::floor(fy);
			float tx = fx - (float)x0;
			float ty = fy - (float)y0;
			int x1 = x0 + 1;
			int y1 = y0 + 1;
			if (clampToTile)
			{
				x0 = std::clamp(x0, pxLo, pxHi);
				x1 = std::clamp(x1, pxLo, pxHi);
				y0 = std::clamp(y0, pyLo, pyHi);
				y1 = std::clamp(y1, pyLo, pyHi);
			}
			else
			{
				auto wrapIdx = [](int i, int n) -> int {
					int m = i % n;
					return (m < 0) ? (m + n) : m;
				};
				x0 = wrapIdx(x0, v.rw);
				x1 = wrapIdx(x1, v.rw);
				y0 = wrapIdx(y0, v.rh);
				y1 = wrapIdx(y1, v.rh);
			}
			float a00 = (float)ReadAlphaAtLocal(v, x0, y0);
			float a10 = (float)ReadAlphaAtLocal(v, x1, y0);
			float a01 = (float)ReadAlphaAtLocal(v, x0, y1);
			float a11 = (float)ReadAlphaAtLocal(v, x1, y1);
			return (a00 * (1.0f - tx) + a10 * tx) * (1.0f - ty) + (a01 * (1.0f - tx) + a11 * tx) * ty;
		}

		inline FVec3 UnpackNormal(uint32_t packed)
		{
			float x = (float)(packed & 255u) / 127.0f - 1.0f;
			float y = (float)((packed >> 8u) & 255u) / 127.0f - 1.0f;
			float z = (float)((packed >> 16u) & 255u) / 127.0f - 1.0f;
			return FVec3(x, y, z).normalized();
		}

		inline FVec3 UnpackTangent(uint32_t packed)
		{
			if (packed == 0)
				return FVec3(0.0f, 0.0f, 0.0f);
			float x = (float)(packed & 255u) / 127.0f - 1.0f;
			float y = (float)((packed >> 8u) & 255u) / 127.0f - 1.0f;
			float z = (float)((packed >> 16u) & 255u) / 127.0f - 1.0f;
			return FVec3(x, y, z);
		}

		inline uint32_t BilerpColor(uint32_t c00, uint32_t c10, uint32_t c11, uint32_t c01, float s, float t)
		{
			if (c00 == c10 && c00 == c11 && c00 == c01)
				return c00;
			const float w00 = (1.0f - s) * (1.0f - t);
			const float w10 = s * (1.0f - t);
			const float w11 = s * t;
			const float w01 = (1.0f - s) * t;
			auto ch = [&](unsigned shift) -> uint32_t {
				float val =
					((float)((c00 >> shift) & 255u)) * w00 +
					((float)((c10 >> shift) & 255u)) * w10 +
					((float)((c11 >> shift) & 255u)) * w11 +
					((float)((c01 >> shift) & 255u)) * w01;
				return (uint32_t)std::clamp((int)std::lround(val), 0, 255) << shift;
			};
			return ch(0) | ch(8) | ch(16) | ch(24);
		}

		inline uint32_t BilerpColor3(uint32_t c0, uint32_t c1, uint32_t c2, float w0, float w1, float w2)
		{
			if (c0 == c1 && c0 == c2)
				return c0;
			auto ch = [&](unsigned shift) -> uint32_t {
				float val =
					((float)((c0 >> shift) & 255u)) * w0 +
					((float)((c1 >> shift) & 255u)) * w1 +
					((float)((c2 >> shift) & 255u)) * w2;
				return (uint32_t)std::clamp((int)std::lround(val), 0, 255) << shift;
			};
			return ch(0) | ch(8) | ch(16) | ch(24);
		}

		inline uint32_t PickCornerData(const Vertex& v00, const Vertex& v10, const Vertex& v11, const Vertex& v01, float s, float t)
		{
			uint32_t d00 = v00.data & 0x0000FFFFu;
			uint32_t d10 = v10.data & 0x0000FFFFu;
			uint32_t d11 = v11.data & 0x0000FFFFu;
			uint32_t d01 = v01.data & 0x0000FFFFu;
			if (d00 == d10 && d00 == d11 && d00 == d01)
				return d00;
			const Vertex& chosen = (s < 0.5f) ? ((t < 0.5f) ? v00 : v01) : ((t < 0.5f) ? v10 : v11);
			return chosen.data & 0x0000FFFFu;
		}

		inline bool SameVertex(const Vertex& a, const Vertex& b)
		{
			if (std::abs(a.x - b.x) > 1e-4f || std::abs(a.y - b.y) > 1e-4f || std::abs(a.z - b.z) > 1e-4f)
				return false;
			if (std::abs(a.u - b.u) > 1e-4f || std::abs(a.v - b.v) > 1e-4f)
				return false;
			FVec3 na = UnpackNormal(a.normal);
			FVec3 nb = UnpackNormal(b.normal);
			return na.dot(nb) > 0.99f;
		}

		inline FVec3 TriWindingNormal(const Vertex& a, const Vertex& b, const Vertex& c)
		{
			FVec3 pa(a.x, a.y, a.z);
			FVec3 pb(b.x, b.y, b.z);
			FVec3 pc(c.x, c.y, c.z);
			return (pb - pa).cross(pc - pa);
		}

		struct OutMeshBuilder
		{
			std::vector<Vertex> verts;
			std::vector<uint32_t> indices;

			size_t triCount() const { return indices.size() / 3; }

			void appendTri(const Vertex& a, const Vertex& b, const Vertex& c)
			{
				uint32_t base = (uint32_t)verts.size();
				verts.push_back(a);
				verts.push_back(b);
				verts.push_back(c);
				indices.push_back(base + 0);
				indices.push_back(base + 1);
				indices.push_back(base + 2);
			}

			void appendQuadWound(const Vertex& a0, const Vertex& a1, const Vertex& a2, const Vertex& a3, const FVec3& frontDir)
			{
				uint32_t base = (uint32_t)verts.size();
				verts.push_back(a0);
				verts.push_back(a1);
				verts.push_back(a2);
				verts.push_back(a3);
				FVec3 p0(a0.x, a0.y, a0.z);
				FVec3 p1(a1.x, a1.y, a1.z);
				FVec3 p2(a2.x, a2.y, a2.z);
				FVec3 cross012 = (p1 - p0).cross(p2 - p0);
				float orient = cross012.dot(frontDir);
				if (cross012.len2() < 1e-12f)
				{
					FVec3 p3(a3.x, a3.y, a3.z);
					orient = (p2 - p0).cross(p3 - p0).dot(frontDir);
				}
				if (orient >= 0.0f)
				{
					indices.push_back(base + 0);
					indices.push_back(base + 1);
					indices.push_back(base + 2);
					indices.push_back(base + 0);
					indices.push_back(base + 2);
					indices.push_back(base + 3);
				}
				else
				{
					indices.push_back(base + 0);
					indices.push_back(base + 3);
					indices.push_back(base + 2);
					indices.push_back(base + 0);
					indices.push_back(base + 2);
					indices.push_back(base + 1);
				}
			}
		};

		Vertex MakeQuadVertex(const Vertex& q0, const Vertex& q1, const Vertex& q2, const Vertex& q3,
			float s, float t, const FVec3& dispOffset, const FVec3& surfNormal, bool useOwnTangent, const FVec3& tangentVec)
		{
			const float w00 = (1.0f - s) * (1.0f - t);
			const float w10 = s * (1.0f - t);
			const float w11 = s * t;
			const float w01 = (1.0f - s) * t;
			Vertex v;
			v.x = q0.x * w00 + q1.x * w10 + q2.x * w11 + q3.x * w01 + dispOffset.x;
			v.y = q0.y * w00 + q1.y * w10 + q2.y * w11 + q3.y * w01 + dispOffset.y;
			v.z = q0.z * w00 + q1.z * w10 + q2.z * w11 + q3.z * w01 + dispOffset.z;
			v.u = q0.u * w00 + q1.u * w10 + q2.u * w11 + q3.u * w01;
			v.v = q0.v * w00 + q1.v * w10 + q2.v * w11 + q3.v * w01;
			v.color = BilerpColor(q0.color, q1.color, q2.color, q3.color, s, t);
			v.data = PickCornerData(q0, q1, q2, q3, s, t);
			v.SetNormal(surfNormal.x, surfNormal.y, surfNormal.z);
			if (useOwnTangent)
				v.SetTangent(tangentVec.x, tangentVec.y, tangentVec.z);
			else
				v.tangent = q0.tangent;
			return v;
		}

		Vertex MakeWallVertex(const Vertex& q0, const Vertex& q1, const Vertex& q2, const Vertex& q3,
			float geomS, float geomT, float uvS, float uvT, float extHeight, const FVec3& faceN, const FVec3& wallNormal)
		{
			const float gw00 = (1.0f - geomS) * (1.0f - geomT);
			const float gw10 = geomS * (1.0f - geomT);
			const float gw11 = geomS * geomT;
			const float gw01 = (1.0f - geomS) * geomT;

			const float uw00 = (1.0f - uvS) * (1.0f - uvT);
			const float uw10 = uvS * (1.0f - uvT);
			const float uw11 = uvS * uvT;
			const float uw01 = (1.0f - uvS) * uvT;

			Vertex v;
			v.x = q0.x * gw00 + q1.x * gw10 + q2.x * gw11 + q3.x * gw01 + faceN.x * extHeight;
			v.y = q0.y * gw00 + q1.y * gw10 + q2.y * gw11 + q3.y * gw01 + faceN.y * extHeight;
			v.z = q0.z * gw00 + q1.z * gw10 + q2.z * gw11 + q3.z * gw01 + faceN.z * extHeight;
			v.u = q0.u * uw00 + q1.u * uw10 + q2.u * uw11 + q3.u * uw01;
			v.v = q0.v * uw00 + q1.v * uw10 + q2.v * uw11 + q3.v * uw01;
			v.color = BilerpColor(q0.color, q1.color, q2.color, q3.color, geomS, geomT);
			v.data = PickCornerData(q0, q1, q2, q3, geomS, geomT);
			v.SetNormal(wallNormal.x, wallNormal.y, wallNormal.z);
			v.SetTangent(0.0, 0.0, 0.0);
			return v;
		}

		int FaceBitFromLocalNormal(const FVec3& n)
		{
			float ax = std::abs(n.x), ay = std::abs(n.y), az = std::abs(n.z);
			if (az >= ax && az >= ay)
				return (n.z >= 0.0f) ? 0 : 1; // Top (+Z) / Bottom (-Z)
			if (ay >= ax)
				return (n.y < 0.0f) ? 2 : 3;  // Front (-Y) / Back (+Y)
			return (n.x >= 0.0f) ? 4 : 5;     // Right (+X) / Left (-X)
		}

		void ProcessQuad(
			OutMeshBuilder& out,
			const Vertex& q0, const Vertex& q1, const Vertex& q2, const Vertex& q3,
			const Vertex& rawT0a, const Vertex& rawT0b, const Vertex& rawT0c,
			const Vertex& rawT1a, const Vertex& rawT1b, const Vertex& rawT1c,
			const SpriteImgView& normView, const SpriteImgView& diffView,
			const DispRenderState& st, IntType mode, IntType maxRes, float effPomDepth, IntType faceMask)
		{
			auto appendRawQuad = [&]() {
				out.appendTri(rawT0a, rawT0b, rawT0c);
				out.appendTri(rawT1a, rawT1b, rawT1c);
			};

			if (faceMask != 63)
			{
				if (faceMask <= 0)
				{
					appendRawQuad();
					return;
				}
				FVec3 checkN = (UnpackNormal(q0.normal) + UnpackNormal(q1.normal) + UnpackNormal(q2.normal) + UnpackNormal(q3.normal))
					.normalized(TriWindingNormal(rawT0a, rawT0b, rawT0c).normalized());
				if ((faceMask & (1 << FaceBitFromLocalNormal(checkN))) == 0)
				{
					appendRawQuad();
					return;
				}
			}

			FVec3 p0(q0.x, q0.y, q0.z);
			FVec3 p1(q1.x, q1.y, q1.z);
			FVec3 p2(q2.x, q2.y, q2.z);
			FVec3 p3(q3.x, q3.y, q3.z);

			FVec3 dS = ((p1 - p0) + (p2 - p3)) * 0.5f;
			FVec3 dT = ((p3 - p0) + (p2 - p1)) * 0.5f;
			float worldLenS = dS.len();
			float worldLenT = dT.len();
			if (worldLenS < 1e-4f || worldLenT < 1e-4f)
			{
				appendRawQuad();
				return;
			}

			float duS = 0.5f * ((q1.u - q0.u) + (q2.u - q3.u));
			float dvS = 0.5f * ((q1.v - q0.v) + (q2.v - q3.v));
			float duT = 0.5f * ((q3.u - q0.u) + (q2.u - q1.u));
			float dvT = 0.5f * ((q3.v - q0.v) + (q2.v - q1.v));

			float pixSpanS = std::hypot(duS * (float)normView.rw, dvS * (float)normView.rh);
			float pixSpanT = std::hypot(duT * (float)normView.rw, dvT * (float)normView.rh);
			if (pixSpanS < 0.5f || pixSpanT < 0.5f)
			{
				appendRawQuad();
				return;
			}

			float gridX = std::max(1.0f, std::abs(st.tileGridX));
			float gridY = std::max(1.0f, std::abs(st.tileGridY));
			float tileFracS = std::hypot(duS * gridX, dvS * gridY);
			float tileFracT = std::hypot(duT * gridX, dvT * gridY);
			if (tileFracS > 4.0f || tileFracT > 4.0f)
			{
				appendRawQuad();
				return;
			}

			bool clampToTile = (st.tileGridX > 1.5f || st.tileGridY > 1.5f);
			float tileWorldSize = std::clamp(
				0.5f * (worldLenS / std::max(0.05f, tileFracS) + worldLenT / std::max(0.05f, tileFracT)),
				1.0f, 64.0f);
			float maxDisp = tileWorldSize * effPomDepth;

			float uMin = std::min({ q0.u, q1.u, q2.u, q3.u });
			float uMax = std::max({ q0.u, q1.u, q2.u, q3.u });
			float vMin = std::min({ q0.v, q1.v, q2.v, q3.v });
			float vMax = std::max({ q0.v, q1.v, q2.v, q3.v });
			float padU = 0.25f / (float)normView.rw;
			float padV = 0.25f / (float)normView.rh;
			float uLo = (uMax - uMin > padU * 2.0f) ? (uMin + padU) : (0.5f * (uMin + uMax));
			float uHi = (uMax - uMin > padU * 2.0f) ? (uMax - padU) : (0.5f * (uMin + uMax));
			float vLo = (vMax - vMin > padV * 2.0f) ? (vMin + padV) : (0.5f * (vMin + vMax));
			float vHi = (vMax - vMin > padV * 2.0f) ? (vMax - padV) : (0.5f * (vMin + vMax));

			int resS = std::clamp((int)std::llround(pixSpanS), 2, (int)maxRes);
			int resT = std::clamp((int)std::llround(pixSpanT), 2, (int)maxRes);

			FVec3 faceN = UnpackNormal(q0.normal);
			FVec3 srcWinding = TriWindingNormal(rawT0a, rawT0b, rawT0c);
			float signFlip = (srcWinding.dot(faceN) >= 0.0f) ? 1.0f : -1.0f;
			FVec3 frontFaceDir = faceN * signFlip;

			if (mode == 1)
			{
				// Mode 1: True 3D Voxel Extrusion with greedy-merged flat islands and side walls
				const int cellCount = resS * resT;
				std::vector<uint8_t> hBytes(cellCount, 0);
				std::vector<uint8_t> opaque(cellCount, 0);
				uint8_t minH = 255;
				uint8_t maxH = 0;
				bool anyOpaque = false;
				bool anyNonZero = false;

				for (int y = 0; y < resT; ++y)
				{
					float tMid = ((float)y + 0.5f) / (float)resT;
					for (int x = 0; x < resS; ++x)
					{
						float sMid = ((float)x + 0.5f) / (float)resS;
						float u = q0.u * (1.0f - sMid) * (1.0f - tMid) + q1.u * sMid * (1.0f - tMid) + q2.u * sMid * tMid + q3.u * (1.0f - sMid) * tMid;
						float v = q0.v * (1.0f - sMid) * (1.0f - tMid) + q1.v * sMid * (1.0f - tMid) + q2.v * sMid * tMid + q3.v * (1.0f - sMid) * tMid;
						uint8_t da = diffView.valid() ? SampleBytePoint(diffView, u, v, clampToTile, uLo, uHi, vLo, vHi) : 255;
						bool isOpq = (da >= 16);
						uint8_t hb = SampleBytePoint(normView, u, v, clampToTile, uLo, uHi, vLo, vHi);
						int idx = y * resS + x;
						opaque[idx] = isOpq ? 1 : 0;
						hBytes[idx] = hb;
						if (isOpq)
						{
							anyOpaque = true;
							if (hb > 0) anyNonZero = true;
							if (hb < minH) minH = hb;
							if (hb > maxH) maxH = hb;
						}
					}
				}

				if (!anyOpaque || !anyNonZero || (maxH - minH) < 4)
				{
					appendRawQuad();
					return;
				}

				std::vector<float> ext(cellCount, 0.0f);
				for (int i = 0; i < cellCount; ++i)
				{
					if (opaque[i] && hBytes[i] > minH)
						ext[i] = ((float)(hBytes[i] - minH) / 255.0f) * maxDisp;
				}

				bool uniformColorData =
					(q0.color == q1.color && q0.color == q2.color && q0.color == q3.color) &&
					((q0.data & 0x0000FFFFu) == (q1.data & 0x0000FFFFu) &&
					 (q0.data & 0x0000FFFFu) == (q2.data & 0x0000FFFFu) &&
					 (q0.data & 0x0000FFFFu) == (q3.data & 0x0000FFFFu));

				// Greedy-merged top faces
				std::vector<uint8_t> visited(cellCount, 0);
				FVec3 zeroTan(0.0f, 0.0f, 0.0f);
				for (int y = 0; y < resT; ++y)
				{
					for (int x = 0; x < resS; ++x)
					{
						int idx = y * resS + x;
						if (visited[idx] || !opaque[idx])
							continue;
						const uint8_t targetH = hBytes[idx];
						int w = 1;
						if (uniformColorData)
						{
							while (x + w < resS)
							{
								int nIdx = y * resS + (x + w);
								if (visited[nIdx] || !opaque[nIdx] || hBytes[nIdx] != targetH)
									break;
								w++;
							}
						}
						int h = 1;
						if (uniformColorData)
						{
							while (y + h < resT)
							{
								bool rowOk = true;
								for (int kx = 0; kx < w; ++kx)
								{
									int rIdx = (y + h) * resS + (x + kx);
									if (visited[rIdx] || !opaque[rIdx] || hBytes[rIdx] != targetH)
									{
										rowOk = false;
										break;
									}
								}
								if (!rowOk)
									break;
								h++;
							}
						}
						for (int ky = 0; ky < h; ++ky)
							for (int kx = 0; kx < w; ++kx)
								visited[(y + ky) * resS + (x + kx)] = 1;

						float s0 = (float)x / (float)resS;
						float s1 = (float)(x + w) / (float)resS;
						float t0 = (float)y / (float)resT;
						float t1 = (float)(y + h) / (float)resT;
						FVec3 off = faceN * ext[idx];
						Vertex v00 = MakeQuadVertex(q0, q1, q2, q3, s0, t0, off, faceN, false, zeroTan);
						Vertex v10 = MakeQuadVertex(q0, q1, q2, q3, s1, t0, off, faceN, false, zeroTan);
						Vertex v11 = MakeQuadVertex(q0, q1, q2, q3, s1, t1, off, faceN, false, zeroTan);
						Vertex v01 = MakeQuadVertex(q0, q1, q2, q3, s0, t1, off, faceN, false, zeroTan);
						out.appendQuadWound(v00, v10, v11, v01, frontFaceDir);
					}
				}

				// Watertight vertical walls (internal height transitions + outer perimeter skirts)
				FVec3 unitS = dS.normalized(FVec3(1.0f, 0.0f, 0.0f));
				FVec3 unitT = dT.normalized(FVec3(0.0f, 1.0f, 0.0f));

				// Horizontal edge walls along S (between y-1 and y, y = 0..resT)
				for (int y = 0; y <= resT; ++y)
				{
					int x = 0;
					while (x < resS)
					{
						bool opA = (y > 0) && opaque[(y - 1) * resS + x];
						bool opB = (y < resT) && opaque[y * resS + x];
						float eA = opA ? ext[(y - 1) * resS + x] : 0.0f;
						float eB = opB ? ext[y * resS + x] : 0.0f;
						if (std::abs(eA - eB) <= 0.0005f)
						{
							x++;
							continue;
						}
						bool highFromA = (eA > eB);
						float eLo = std::min(eA, eB);
						float eHi = std::max(eA, eB);
						int xEnd = x + 1;
						while (xEnd < resS)
						{
							bool nOpA = (y > 0) && opaque[(y - 1) * resS + xEnd];
							bool nOpB = (y < resT) && opaque[y * resS + xEnd];
							float nEA = nOpA ? ext[(y - 1) * resS + xEnd] : 0.0f;
							float nEB = nOpB ? ext[y * resS + xEnd] : 0.0f;
							if (std::abs(nEA - eA) > 0.0005f || std::abs(nEB - eB) > 0.0005f)
								break;
							xEnd++;
						}
						float gT = (float)y / (float)resT;
						float gS0 = (float)x / (float)resS;
						float gS1 = (float)xEnd / (float)resS;
						int hiY = highFromA ? (y - 1) : y;
						float uvT = ((float)hiY + 0.5f) / (float)resT;
						float insetS = 0.15f / (float)resS;
						float uvS0 = std::min(gS0 + insetS, ((float)xEnd - 0.5f) / (float)resS);
						float uvS1 = std::max(gS1 - insetS, ((float)x + 0.5f) / (float)resS);
						FVec3 wallN = highFromA ? unitT : -unitT;
						FVec3 wallFront = wallN * signFlip;

						Vertex b0 = MakeWallVertex(q0, q1, q2, q3, gS0, gT, uvS0, uvT, eLo, faceN, wallN);
						Vertex b1 = MakeWallVertex(q0, q1, q2, q3, gS1, gT, uvS1, uvT, eLo, faceN, wallN);
						Vertex h1 = MakeWallVertex(q0, q1, q2, q3, gS1, gT, uvS1, uvT, eHi, faceN, wallN);
						Vertex h0 = MakeWallVertex(q0, q1, q2, q3, gS0, gT, uvS0, uvT, eHi, faceN, wallN);
						out.appendQuadWound(b0, b1, h1, h0, wallFront);
						x = xEnd;
					}
				}

				// Vertical edge walls along T (between x-1 and x, x = 0..resS)
				for (int x = 0; x <= resS; ++x)
				{
					int y = 0;
					while (y < resT)
					{
						bool opA = (x > 0) && opaque[y * resS + (x - 1)];
						bool opB = (x < resS) && opaque[y * resS + x];
						float eA = opA ? ext[y * resS + (x - 1)] : 0.0f;
						float eB = opB ? ext[y * resS + x] : 0.0f;
						if (std::abs(eA - eB) <= 0.0005f)
						{
							y++;
							continue;
						}
						bool highFromA = (eA > eB);
						float eLo = std::min(eA, eB);
						float eHi = std::max(eA, eB);
						int yEnd = y + 1;
						while (yEnd < resT)
						{
							bool nOpA = (x > 0) && opaque[yEnd * resS + (x - 1)];
							bool nOpB = (x < resS) && opaque[yEnd * resS + x];
							float nEA = nOpA ? ext[yEnd * resS + (x - 1)] : 0.0f;
							float nEB = nOpB ? ext[yEnd * resS + x] : 0.0f;
							if (std::abs(nEA - eA) > 0.0005f || std::abs(nEB - eB) > 0.0005f)
								break;
							yEnd++;
						}
						float gS = (float)x / (float)resS;
						float gT0 = (float)y / (float)resT;
						float gT1 = (float)yEnd / (float)resT;
						int hiX = highFromA ? (x - 1) : x;
						float uvS = ((float)hiX + 0.5f) / (float)resS;
						float insetT = 0.15f / (float)resT;
						float uvT0 = std::min(gT0 + insetT, ((float)yEnd - 0.5f) / (float)resT);
						float uvT1 = std::max(gT1 - insetT, ((float)y + 0.5f) / (float)resT);
						FVec3 wallN = highFromA ? unitS : -unitS;
						FVec3 wallFront = wallN * signFlip;

						Vertex b0 = MakeWallVertex(q0, q1, q2, q3, gS, gT0, uvS, uvT0, eLo, faceN, wallN);
						Vertex b1 = MakeWallVertex(q0, q1, q2, q3, gS, gT1, uvS, uvT1, eLo, faceN, wallN);
						Vertex h1 = MakeWallVertex(q0, q1, q2, q3, gS, gT1, uvS, uvT1, eHi, faceN, wallN);
						Vertex h0 = MakeWallVertex(q0, q1, q2, q3, gS, gT0, uvS, uvT0, eHi, faceN, wallN);
						out.appendQuadWound(b0, b1, h1, h0, wallFront);
						y = yEnd;
					}
				}
			}
			else
			{
				// Mode 2: Smooth Subdivided Displacement + watertight outer perimeter skirts
				int pxLo = clampToTile ? std::clamp((int)std::floor(uLo * (float)normView.rw), 0, normView.rw - 1) : 0;
				int pxHi = clampToTile ? std::clamp((int)std::floor(uHi * (float)normView.rw), 0, normView.rw - 1) : (normView.rw - 1);
				int pyLo = clampToTile ? std::clamp((int)std::floor(vLo * (float)normView.rh), 0, normView.rh - 1) : 0;
				int pyHi = clampToTile ? std::clamp((int)std::floor(vHi * (float)normView.rh), 0, normView.rh - 1) : (normView.rh - 1);
				if (pxLo > pxHi) std::swap(pxLo, pxHi);
				if (pyLo > pyHi) std::swap(pyLo, pyHi);

				const int gw = resS + 1;
				const int gh = resT + 1;
				std::vector<float> hGrid(gw * gh, 0.0f);
				std::vector<uint8_t> opqGrid(gw * gh, 1);
				float minH = 255.0f;
				float maxH = 0.0f;
				bool anyOpaque = false;

				for (int iy = 0; iy < gh; ++iy)
				{
					float t = (float)iy / (float)resT;
					for (int ix = 0; ix < gw; ++ix)
					{
						float s = (float)ix / (float)resS;
						float u = q0.u * (1.0f - s) * (1.0f - t) + q1.u * s * (1.0f - t) + q2.u * s * t + q3.u * (1.0f - s) * t;
						float v = q0.v * (1.0f - s) * (1.0f - t) + q1.v * s * (1.0f - t) + q2.v * s * t + q3.v * (1.0f - s) * t;
						uint8_t da = diffView.valid() ? SampleBytePoint(diffView, u, v, clampToTile, uLo, uHi, vLo, vHi) : 255;
						bool isOpq = (da >= 16);
						float hVal = SampleHeightBilinear(normView, u, v, clampToTile, uLo, uHi, vLo, vHi, pxLo, pxHi, pyLo, pyHi);
						int idx = iy * gw + ix;
						hGrid[idx] = hVal;
						opqGrid[idx] = isOpq ? 1 : 0;
						if (isOpq)
						{
							anyOpaque = true;
							if (hVal < minH) minH = hVal;
							if (hVal > maxH) maxH = hVal;
						}
					}
				}

				if (!anyOpaque || (maxH - minH) < 4.0f)
				{
					appendRawQuad();
					return;
				}

				std::vector<float> disp(gw * gh, 0.0f);
				std::vector<FVec3> posGrid(gw * gh);
				for (int iy = 0; iy < gh; ++iy)
				{
					float t = (float)iy / (float)resT;
					for (int ix = 0; ix < gw; ++ix)
					{
						float s = (float)ix / (float)resS;
						int idx = iy * gw + ix;
						float d = (opqGrid[idx] && hGrid[idx] > minH) ? (((hGrid[idx] - minH) / 255.0f) * maxDisp) : 0.0f;
						disp[idx] = d;
						float w00 = (1.0f - s) * (1.0f - t);
						float w10 = s * (1.0f - t);
						float w11 = s * t;
						float w01 = (1.0f - s) * t;
						posGrid[idx] = FVec3(
							q0.x * w00 + q1.x * w10 + q2.x * w11 + q3.x * w01 + faceN.x * d,
							q0.y * w00 + q1.y * w10 + q2.y * w11 + q3.y * w01 + faceN.y * d,
							q0.z * w00 + q1.z * w10 + q2.z * w11 + q3.z * w01 + faceN.z * d
						);
					}
				}

				FVec3 origT = UnpackTangent(q0.tangent);
				std::vector<Vertex> vertGrid(gw * gh);
				for (int iy = 0; iy < gh; ++iy)
				{
					int y0 = std::max(0, iy - 1);
					int y1 = std::min(resT, iy + 1);
					float t = (float)iy / (float)resT;
					for (int ix = 0; ix < gw; ++ix)
					{
						int x0 = std::max(0, ix - 1);
						int x1 = std::min(resS, ix + 1);
						float s = (float)ix / (float)resS;
						int idx = iy * gw + ix;
						FVec3 dPx = posGrid[iy * gw + x1] - posGrid[iy * gw + x0];
						FVec3 dPy = posGrid[y1 * gw + ix] - posGrid[y0 * gw + ix];
						FVec3 gN = dPx.cross(dPy);
						if (gN.dot(faceN) < 0.0f)
							gN = -gN;
						FVec3 smoothN = (gN.len2() > 1e-10f) ? gN.normalized(faceN) : faceN;
						FVec3 useTan = origT;
						bool hasTan = (origT.len2() > 1e-4f);
						if (hasTan)
						{
							useTan = (origT - smoothN * origT.dot(smoothN)).normalized();
							if (useTan.len2() < 1e-4f) hasTan = false;
						}
						vertGrid[idx] = MakeQuadVertex(q0, q1, q2, q3, s, t, faceN * disp[idx], smoothN, hasTan, useTan);
					}
				}

				for (int y = 0; y < resT; ++y)
				{
					for (int x = 0; x < resS; ++x)
					{
						int i00 = y * gw + x;
						int i10 = y * gw + (x + 1);
						int i11 = (y + 1) * gw + (x + 1);
						int i01 = (y + 1) * gw + x;
						if (diffView.valid() && !(opqGrid[i00] || opqGrid[i10] || opqGrid[i11] || opqGrid[i01]))
							continue;
						out.appendQuadWound(vertGrid[i00], vertGrid[i10], vertGrid[i11], vertGrid[i01], frontFaceDir);
					}
				}

				// Watertight perimeter skirt strips along all 4 borders dropping back to offset = 0
				FVec3 unitS = dS.normalized(FVec3(1.0f, 0.0f, 0.0f));
				FVec3 unitT = dT.normalized(FVec3(0.0f, 1.0f, 0.0f));
				auto emitSkirtEdge = [&](bool horizontal, bool atEnd) {
					int count = horizontal ? resS : resT;
					FVec3 wallN = horizontal ? (atEnd ? unitT : -unitT) : (atEnd ? unitS : -unitS);
					FVec3 wallFront = wallN * signFlip;
					for (int i = 0; i < count; ++i)
					{
						int ix0 = horizontal ? i : (atEnd ? resS : 0);
						int iy0 = horizontal ? (atEnd ? resT : 0) : i;
						int ix1 = horizontal ? (i + 1) : ix0;
						int iy1 = horizontal ? iy0 : (i + 1);
						float e0 = disp[iy0 * gw + ix0];
						float e1 = disp[iy1 * gw + ix1];
						if (e0 <= 0.0005f && e1 <= 0.0005f)
							continue;
						float s0 = (float)ix0 / (float)resS;
						float t0 = (float)iy0 / (float)resT;
						float s1 = (float)ix1 / (float)resS;
						float t1 = (float)iy1 / (float)resT;
						Vertex b0 = MakeWallVertex(q0, q1, q2, q3, s0, t0, s0, t0, 0.0f, faceN, wallN);
						Vertex b1 = MakeWallVertex(q0, q1, q2, q3, s1, t1, s1, t1, 0.0f, faceN, wallN);
						Vertex h1 = MakeWallVertex(q0, q1, q2, q3, s1, t1, s1, t1, e1, faceN, wallN);
						Vertex h0 = MakeWallVertex(q0, q1, q2, q3, s0, t0, s0, t0, e0, faceN, wallN);
						out.appendQuadWound(b0, b1, h1, h0, wallFront);
					}
				};
				emitSkirtEdge(true, false);
				emitSkirtEdge(true, true);
				emitSkirtEdge(false, false);
				emitSkirtEdge(false, true);
			}
		}

		void ProcessStandaloneTriangle(
			OutMeshBuilder& out,
			const Vertex& a, const Vertex& b, const Vertex& c,
			const SpriteImgView& normView, const SpriteImgView& diffView,
			const DispRenderState& st, IntType mode, IntType maxRes, float effPomDepth, IntType faceMask)
		{
			if (mode != 2)
			{
				out.appendTri(a, b, c);
				return;
			}
			if (faceMask != 63)
			{
				if (faceMask <= 0)
				{
					out.appendTri(a, b, c);
					return;
				}
				FVec3 triN = (UnpackNormal(a.normal) + UnpackNormal(b.normal) + UnpackNormal(c.normal))
					.normalized(TriWindingNormal(a, b, c).normalized());
				if ((faceMask & (1 << FaceBitFromLocalNormal(triN))) == 0)
				{
					out.appendTri(a, b, c);
					return;
				}
			}

			FVec3 pa(a.x, a.y, a.z), pb(b.x, b.y, b.z), pc(c.x, c.y, c.z);
			float eAB = (pb - pa).len(), eBC = (pc - pb).len(), eCA = (pa - pc).len();
			if (eAB < 1e-4f || eBC < 1e-4f || eCA < 1e-4f)
			{
				out.appendTri(a, b, c);
				return;
			}

			float pixSpan = std::max({
				std::hypot((b.u - a.u) * normView.rw, (b.v - a.v) * normView.rh),
				std::hypot((c.u - b.u) * normView.rw, (c.v - b.v) * normView.rh),
				std::hypot((a.u - c.u) * normView.rw, (a.v - c.v) * normView.rh)
			});
			if (pixSpan < 1.5f)
			{
				out.appendTri(a, b, c);
				return;
			}

			bool clampToTile = (st.tileGridX > 1.5f || st.tileGridY > 1.5f);
			float gridX = std::max(1.0f, std::abs(st.tileGridX));
			float gridY = std::max(1.0f, std::abs(st.tileGridY));
			float tileFrac = std::max({
				std::hypot((b.u - a.u) * gridX, (b.v - a.v) * gridY),
				std::hypot((c.u - b.u) * gridX, (c.v - b.v) * gridY),
				std::hypot((a.u - c.u) * gridX, (a.v - c.v) * gridY)
			});
			if (tileFrac > 4.0f)
			{
				out.appendTri(a, b, c);
				return;
			}

			float worldMax = std::max({ eAB, eBC, eCA });
			float tileWorldSize = std::clamp(worldMax / std::max(0.05f, tileFrac), 1.0f, 64.0f);
			float maxDisp = tileWorldSize * effPomDepth;

			float uMin = std::min({ a.u, b.u, c.u });
			float uMax = std::max({ a.u, b.u, c.u });
			float vMin = std::min({ a.v, b.v, c.v });
			float vMax = std::max({ a.v, b.v, c.v });
			float padU = 0.25f / (float)normView.rw;
			float padV = 0.25f / (float)normView.rh;
			float uLo = (uMax - uMin > padU * 2.0f) ? (uMin + padU) : (0.5f * (uMin + uMax));
			float uHi = (uMax - uMin > padU * 2.0f) ? (uMax - padU) : (0.5f * (uMin + uMax));
			float vLo = (vMax - vMin > padV * 2.0f) ? (vMin + padV) : (0.5f * (vMin + vMax));
			float vHi = (vMax - vMin > padV * 2.0f) ? (vMax - padV) : (0.5f * (vMin + vMax));
			int pxLo = clampToTile ? std::clamp((int)std::floor(uLo * (float)normView.rw), 0, normView.rw - 1) : 0;
			int pxHi = clampToTile ? std::clamp((int)std::floor(uHi * (float)normView.rw), 0, normView.rw - 1) : (normView.rw - 1);
			int pyLo = clampToTile ? std::clamp((int)std::floor(vLo * (float)normView.rh), 0, normView.rh - 1) : 0;
			int pyHi = clampToTile ? std::clamp((int)std::floor(vHi * (float)normView.rh), 0, normView.rh - 1) : (normView.rh - 1);
			if (pxLo > pxHi) std::swap(pxLo, pxHi);
			if (pyLo > pyHi) std::swap(pyLo, pyHi);

			int N = std::clamp((int)maxRes / 4, 2, 32);
			FVec3 na = UnpackNormal(a.normal), nb = UnpackNormal(b.normal), nc = UnpackNormal(c.normal);

			std::vector<Vertex> rows((N + 1) * (N + 1));
			std::vector<Vertex> baseRows((N + 1) * (N + 1));
			std::vector<float> dispVals((N + 1) * (N + 1), 0.0f);
			std::vector<float> hVals((N + 1) * (N + 1), 0.0f);
			float minH = 255.0f, maxH = 0.0f;
			for (int i = 0; i <= N; ++i)
			{
				for (int j = 0; j <= N - i; ++j)
				{
					int k = N - i - j;
					float w0 = (float)k / (float)N;
					float w1 = (float)i / (float)N;
					float w2 = (float)j / (float)N;
					float uu = a.u * w0 + b.u * w1 + c.u * w2;
					float vv = a.v * w0 + b.v * w1 + c.v * w2;
					float hVal = SampleHeightBilinear(normView, uu, vv, clampToTile, uLo, uHi, vLo, vHi, pxLo, pxHi, pyLo, pyHi);
					hVals[i * (N + 1) + j] = hVal;
					if (hVal < minH) minH = hVal;
					if (hVal > maxH) maxH = hVal;
				}
			}
			if ((maxH - minH) < 4.0f)
			{
				out.appendTri(a, b, c);
				return;
			}
			for (int i = 0; i <= N; ++i)
			{
				for (int j = 0; j <= N - i; ++j)
				{
					int k = N - i - j;
					float w0 = (float)k / (float)N;
					float w1 = (float)i / (float)N;
					float w2 = (float)j / (float)N;
					float uu = a.u * w0 + b.u * w1 + c.u * w2;
					float vv = a.v * w0 + b.v * w1 + c.v * w2;
					uint8_t da = diffView.valid() ? SampleBytePoint(diffView, uu, vv, clampToTile, uLo, uHi, vLo, vHi) : 255;
					float hVal = hVals[i * (N + 1) + j];
					float disp = (da >= 16 && hVal > minH) ? (((hVal - minH) / 255.0f) * maxDisp) : 0.0f;
					FVec3 nrm = (na * w0 + nb * w1 + nc * w2).normalized(na);
					Vertex bv;
					bv.x = a.x * w0 + b.x * w1 + c.x * w2;
					bv.y = a.y * w0 + b.y * w1 + c.y * w2;
					bv.z = a.z * w0 + b.z * w1 + c.z * w2;
					bv.u = uu;
					bv.v = vv;
					bv.color = BilerpColor3(a.color, b.color, c.color, w0, w1, w2);
					bv.data = a.data & 0x0000FFFFu;
					bv.SetNormal(nrm.x, nrm.y, nrm.z);
					bv.tangent = a.tangent;
					baseRows[i * (N + 1) + j] = bv;
					dispVals[i * (N + 1) + j] = disp;

					Vertex v = bv;
					v.x += nrm.x * disp;
					v.y += nrm.y * disp;
					v.z += nrm.z * disp;
					rows[i * (N + 1) + j] = v;
				}
			}

			// Recompute smooth displaced surface normals from neighboring subdivided triangles
			std::vector<FVec3> accN((N + 1) * (N + 1), FVec3(0.0f, 0.0f, 0.0f));
			const FVec3 origTriN = TriWindingNormal(a, b, c).normalized(na);
			auto accumTriN = [&](int idx0, int idx1, int idx2) {
				FVec3 tn = TriWindingNormal(rows[idx0], rows[idx1], rows[idx2]);
				if (tn.dot(origTriN) < 0.0f) tn = tn * -1.0f;
				accN[idx0] = accN[idx0] + tn;
				accN[idx1] = accN[idx1] + tn;
				accN[idx2] = accN[idx2] + tn;
			};
			for (int i = 0; i < N; ++i)
			{
				for (int j = 0; j < N - i; ++j)
				{
					int id00 = i * (N + 1) + j;
					int id10 = (i + 1) * (N + 1) + j;
					int id01 = i * (N + 1) + (j + 1);
					accumTriN(id00, id10, id01);
					if (i + j + 1 < N)
					{
						int id11 = (i + 1) * (N + 1) + (j + 1);
						accumTriN(id10, id11, id01);
					}
				}
			}
			for (int i = 0; i <= N; ++i)
			{
				for (int j = 0; j <= N - i; ++j)
				{
					int idx = i * (N + 1) + j;
					FVec3 sn = accN[idx].normalized(origTriN);
					rows[idx].SetNormal(sn.x, sn.y, sn.z);
				}
			}

			for (int i = 0; i < N; ++i)
			{
				for (int j = 0; j < N - i; ++j)
				{
					const Vertex& v00 = rows[i * (N + 1) + j];
					const Vertex& v10 = rows[(i + 1) * (N + 1) + j];
					const Vertex& v01 = rows[i * (N + 1) + (j + 1)];
					out.appendTri(v00, v10, v01);
					if (i + j + 1 < N)
					{
						const Vertex& v11 = rows[(i + 1) * (N + 1) + (j + 1)];
						out.appendTri(v10, v11, v01);
					}
				}
			}

			// Emit watertight boundary skirts along all 3 triangle edges to eliminate cracks on displaced 3D models
			auto emitTriEdgeSkirt = [&](int idx0, int idx1) {
				if (dispVals[idx0] <= 0.0005f && dispVals[idx1] <= 0.0005f)
					return;
				const Vertex& b0 = baseRows[idx0];
				const Vertex& b1 = baseRows[idx1];
				const Vertex& h0 = rows[idx0];
				const Vertex& h1 = rows[idx1];
				FVec3 edgeVec(b1.x - b0.x, b1.y - b0.y, b1.z - b0.z);
				FVec3 wallN = edgeVec.cross(origTriN).normalized(origTriN);
				Vertex sb0 = b0, sb1 = b1, sh0 = h0, sh1 = h1;
				sb0.SetNormal(wallN.x, wallN.y, wallN.z);
				sb1.SetNormal(wallN.x, wallN.y, wallN.z);
				sh0.SetNormal(wallN.x, wallN.y, wallN.z);
				sh1.SetNormal(wallN.x, wallN.y, wallN.z);
				out.appendQuadWound(sb0, sb1, sh1, sh0, wallN);
			};
			for (int t = 0; t < N; ++t)
			{
				emitTriEdgeSkirt(t * (N + 1) + 0, (t + 1) * (N + 1) + 0);                     // edge a -> b
				emitTriEdgeSkirt((N - t) * (N + 1) + t, (N - t - 1) * (N + 1) + (t + 1));     // edge b -> c
				emitTriEdgeSkirt(0 * (N + 1) + (N - t), 0 * (N + 1) + (N - t - 1));           // edge c -> a
			}
		}

		uint64_t ComputeGeometrySignature(VertexBuffer* srcBuf)
		{
			if (!srcBuf || srcBuf->meshes.isEmpty())
				return 0;
			Mesh<>* m = srcBuf->meshes[0];
			if (!m || !m->vertexData.Size() || !m->numVertices)
				return 0;
			auto hashFloat = [](float f) -> uint64_t {
				uint32_t bits = 0;
				std::memcpy(&bits, &f, sizeof(bits));
				return (uint64_t)bits;
			};
			uint64_t h = (uint64_t)m->numVertices * 1469598103934665603ULL;
			IntType n = m->numVertices;
			IntType picks[4] = { 0, n / 3, (2 * n) / 3, n - 1 };
			for (IntType idx : picks)
			{
				const Vertex& v = m->vertexData.Value(idx);
				h ^= hashFloat(v.x) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
				h ^= hashFloat(v.y) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
				h ^= hashFloat(v.z) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
			}
			return h;
		}

		VertexBuffer* BuildDisplacedBuffer(
			VertexBuffer* srcBuf, const SpriteImgView& normView, const SpriteImgView& diffView,
			const DispRenderState& st, IntType mode, IntType maxRes, float effPomDepth, IntType faceMask, size_t maxOutputTris, bool* outCapped = nullptr)
		{
			OutMeshBuilder builder;
			IntType approxVerts = std::min<IntType>(srcBuf->numIndices * 4, 65536);
			builder.verts.reserve(approxVerts);
			builder.indices.reserve(approxVerts * 2);
			if (outCapped) *outCapped = false;

			for (Mesh<>* srcMesh : srcBuf->meshes)
			{
				if (!srcMesh || !srcMesh->numIndices || !srcMesh->vertexData.Size() || !srcMesh->indexData.Size())
					continue;
				const IntType totalTris = srcMesh->numIndices / 3;
				for (IntType tri = 0; tri < totalTris; )
				{
					if (builder.triCount() >= maxOutputTris)
					{
						if (outCapped) *outCapped = true;
						for (IntType rem = tri; rem < totalTris; ++rem)
						{
							const Vertex& v0 = srcMesh->vertexData.Value(srcMesh->indexData.Value(rem * 3 + 0));
							const Vertex& v1 = srcMesh->vertexData.Value(srcMesh->indexData.Value(rem * 3 + 1));
							const Vertex& v2 = srcMesh->vertexData.Value(srcMesh->indexData.Value(rem * 3 + 2));
							builder.appendTri(v0, v1, v2);
						}
						break;
					}

					const Vertex& a0 = srcMesh->vertexData.Value(srcMesh->indexData.Value(tri * 3 + 0));
					const Vertex& a1 = srcMesh->vertexData.Value(srcMesh->indexData.Value(tri * 3 + 1));
					const Vertex& a2 = srcMesh->vertexData.Value(srcMesh->indexData.Value(tri * 3 + 2));

					bool pairedQuad = false;
					if (tri + 1 < totalTris)
					{
						const Vertex& b0 = srcMesh->vertexData.Value(srcMesh->indexData.Value((tri + 1) * 3 + 0));
						const Vertex& b1 = srcMesh->vertexData.Value(srcMesh->indexData.Value((tri + 1) * 3 + 1));
						const Vertex& b2 = srcMesh->vertexData.Value(srcMesh->indexData.Value((tri + 1) * 3 + 2));

						FVec3 w0 = TriWindingNormal(a0, a1, a2);
						FVec3 w1 = TriWindingNormal(b0, b1, b2);
						if (w0.len2() > 1e-10f && w1.len2() > 1e-10f && w0.normalized().dot(w1.normalized()) > 0.99f)
						{
							const Vertex* T0[3] = { &a0, &a1, &a2 };
							const Vertex* T1[3] = { &b0, &b1, &b2 };
							bool matched0[3] = { false, false, false };
							bool matched1[3] = { false, false, false };
							int matchCount = 0;
							for (int i = 0; i < 3; ++i)
							{
								for (int j = 0; j < 3; ++j)
								{
									if (!matched1[j] && SameVertex(*T0[i], *T1[j]))
									{
										matched0[i] = true;
										matched1[j] = true;
										matchCount++;
										break;
									}
								}
							}
							if (matchCount == 2)
							{
								int u0 = !matched0[0] ? 0 : (!matched0[1] ? 1 : 2);
								int u1 = !matched1[0] ? 0 : (!matched1[1] ? 1 : 2);
								int s0 = (u0 + 1) % 3;
								int s1 = (u0 + 2) % 3;
								ProcessQuad(builder,
									*T0[u0], *T0[s0], *T1[u1], *T0[s1],
									a0, a1, a2, b0, b1, b2,
									normView, diffView, st, mode, maxRes, effPomDepth, faceMask);
								pairedQuad = true;
								tri += 2;
							}
						}
					}
					if (!pairedQuad)
					{
						ProcessStandaloneTriangle(builder, a0, a1, a2, normView, diffView, st, mode, maxRes, effPomDepth, faceMask);
						tri += 1;
					}
				}
			}

			if (builder.verts.empty() || builder.indices.empty())
				return nullptr;
			if (builder.verts.size() == (size_t)srcBuf->meshes[0]->numVertices && srcBuf->meshes.size() == 1 &&
				builder.indices.size() == (size_t)srcBuf->numIndices)
				return nullptr;

			VertexBuffer* outBuf = new VertexBuffer();
			Mesh<>* mesh = new Mesh<>;
			mesh->numVertices = (IntType)builder.verts.size();
			mesh->numIndices = (IntType)builder.indices.size();
			mesh->vertexData.Alloc(mesh->numVertices);
			mesh->indexData.Alloc(mesh->numIndices);
			std::memcpy(mesh->vertexData.data, builder.verts.data(), builder.verts.size() * sizeof(Vertex));
			std::memcpy(mesh->indexData.data, builder.indices.data(), builder.indices.size() * sizeof(uint32_t));
			mesh->bounds = Bounds(mesh->vertexData);
			mesh->CreateBuffers(mesh->numIndices > MAX_BATCH_INDICES);
			outBuf->meshes.append(mesh);
			outBuf->numIndices = mesh->numIndices;
			return outBuf;
		}

		void QueueDeleteBuffer(VertexBuffer* vbuf)
		{
			if (!vbuf)
				return;
			g_pendingDelete.append({ vbuf, g_frameCounter + 1 });
		}
	}

	void DisplacementResetRenderState()
	{
		g_state = DispRenderState{};
	}

	void DisplacementSetDiffuseSprite(IntType spriteId)
	{
		g_state.diffuseSpriteId = spriteId;
	}

	void DisplacementSetNormalSprite(IntType spriteId)
	{
		g_state.normalSpriteId = spriteId;
	}

	void DisplacementSetTileGrid(float gx, float gy)
	{
		g_state.tileGridX = gx;
		g_state.tileGridY = gy;
	}

	void DisplacementSetWater(BoolType isWater)
	{
		g_state.isWater = isWater;
	}

	void DisplacementSetSky(BoolType isSky)
	{
		g_state.isSky = isSky;
	}

	void DisplacementSetGround(BoolType isGround)
	{
		g_state.isGround = isGround;
	}

	void DisplacementSetObjectOverride(IntType dispMode, RealType pomDepth, IntType dispRes, IntType faceMask)
	{
		g_state.overrideDispMode = dispMode;
		g_state.overridePomDepth = pomDepth;
		g_state.overrideDispRes = dispRes;
		g_state.overrideFaceMask = faceMask & IntType(63);
	}

	void DisplacementSetCurrentTimeline(IntType tlId)
	{
		g_state.currentTimelineId = tlId;
	}

	void DisplacementPrepareFrameBudget()
	{
		for (auto it = g_curFrameTlTris.constBegin(); it != g_curFrameTlTris.constEnd(); ++it)
			g_lastFrameTlTris.insert(it.key(), it.value());
		g_curFrameTlTris.clear();
		g_frameDecision.clear();
		g_allowedTimelines.clear();
		g_frameApprovedTris = 0;
		g_frameBudgetActive = false;

		if (!global::_app || global::_app->project_render_material_maps <= 0 || global::render_list == null_)
			return;

		const IntType maxObjs = clamp(g_project_render_pbr_disp_max_objects, IntType(1), IntType(512));
		const size_t maxSceneTris = (size_t)clamp(g_project_render_pbr_disp_max_tris, IntType(50), IntType(10000)) * 1000ULL;

		VecType cf = global::cam_from;
		double cx = cf.Real(X_), cy = cf.Real(Y_), cz = cf.Real(Z_);

		struct Cand { double distSq; IntType tlId; };
		std::vector<Cand> cands;
		IntType sz = ds_list_size(global::render_list);
		cands.reserve((size_t)std::max<IntType>(0, sz));

		for (IntType i = 0; i < sz; ++i)
		{
			IntType tlId = DsList(global::render_list).Value(i);
			obj_timeline* tl = FindSubAssetOpt(obj_timeline, Object, tlId);
			if (!tl || tl->hide > 0)
				continue;
			IntType tp = (IntType)tl->type;
			if (tp == e_tl_type_SPOT_LIGHT || tp == e_tl_type_POINT_LIGHT ||
				tp == e_tl_type_CAMERA || tp == e_tl_type_AUDIO ||
				tp == e_tl_type_BACKGROUND || tp == e_tl_type_FOLDER ||
				tp == e_tl_type_PARTICLE_SPAWNER)
				continue;

			IntType effMode = 0, effFaceMask = 63;
			tl_ext_get_effective_pbr_disp(tlId, effMode, effFaceMask);
			if ((effMode != 1 && effMode != 2) || (effFaceMask & 63) == 0)
				continue;

			const Matrix& wm = tl->matrix_render.matrix;
			double dx = wm.m[12] - cx;
			double dy = wm.m[13] - cy;
			double dz = wm.m[14] - cz;
			double d2 = dx * dx + dy * dy + dz * dz;
			cands.push_back({ d2, tlId });
		}

		std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) {
			return a.distSq < b.distSq;
		});

		size_t estBudget = 0;
		for (const Cand& c : cands)
		{
			if ((IntType)g_allowedTimelines.size() >= maxObjs)
				break;
			size_t est = g_lastFrameTlTris.value(c.tlId, 0);
			if (est > 0 && estBudget > 0 && estBudget + est > maxSceneTris)
				break;
			g_allowedTimelines.insert(c.tlId);
			estBudget += est;
		}
		g_frameBudgetActive = true;
	}

	void DisplacementOnVertexBufferDestroyed(IntType vbufId)
	{
		for (auto it = g_cache.begin(); it != g_cache.end(); )
		{
			if (it.key().srcVbufId == vbufId)
			{
				QueueDeleteBuffer(it.value().vbuf);
				it = g_cache.erase(it);
			}
			else
				++it;
		}
	}

	void DisplacementOnSpriteDestroyed(IntType spriteId)
	{
		g_spriteHasHeight.remove(spriteId);
		for (auto it = g_cache.begin(); it != g_cache.end(); )
		{
			if (it.key().normalSpriteId == spriteId || it.value().diffuseSpriteId == spriteId)
			{
				QueueDeleteBuffer(it.value().vbuf);
				it = g_cache.erase(it);
			}
			else
				++it;
		}
	}

	void DisplacementClearCache()
	{
		for (auto it = g_cache.begin(); it != g_cache.end(); ++it)
			QueueDeleteBuffer(it.value().vbuf);
		g_cache.clear();
		g_spriteHasHeight.clear();
		g_allowedTimelines.clear();
		g_lastFrameTlTris.clear();
		g_curFrameTlTris.clear();
		g_frameDecision.clear();
		g_frameBudgetActive = false;
	}

	void DisplacementEndFrame()
	{
		g_frameCounter++;
		for (int i = g_pendingDelete.size() - 1; i >= 0; --i)
		{
			if (g_frameCounter >= g_pendingDelete[i].deleteAfterFrame)
			{
				VertexBuffer* vbuf = g_pendingDelete[i].vbuf;
				g_pendingDelete.removeAt(i);
				delete vbuf;
			}
		}
	}

	VertexBuffer* DisplacementResolveBuffer(VertexBuffer* srcBuf)
	{
		if (!global::_app || global::_app->project_render_material_maps <= 0)
			return nullptr;
		const IntType effMode = (g_state.overrideDispMode >= 0) ? g_state.overrideDispMode : g_project_render_pbr_disp_mode;
		const RealType effDepth = (g_state.overridePomDepth >= 0.0) ? g_state.overridePomDepth : g_project_render_pbr_pom_depth;
		const IntType effFaceMask = g_state.overrideFaceMask & IntType(63);
		if (effMode != 1 && effMode != 2)
			return nullptr;
		if (effDepth <= 0.0001)
			return nullptr;
		if (effFaceMask == 0)
			return nullptr;
		if (g_state.isWater || g_state.isSky || g_state.isGround)
			return nullptr;
		if (g_state.normalSpriteId == null_ || g_state.normalSpriteId <= 0 || g_state.normalSpriteId == ID_spr_default_normal)
			return nullptr;
		if (!srcBuf || srcBuf->meshes.isEmpty())
			return nullptr;

		const bool trackTl = (g_frameBudgetActive && g_state.currentTimelineId != null_);
		const QPair<IntType, IntType> decKey(g_state.currentTimelineId, srcBuf->id);
		if (trackTl)
		{
			if (!g_allowedTimelines.contains(g_state.currentTimelineId))
				return nullptr;
			auto decIt = g_frameDecision.constFind(decKey);
			if (decIt != g_frameDecision.constEnd() && decIt.value() < 0)
				return nullptr;
		}

		IntType totalSrcTris = 0;
		for (Mesh<>* m : srcBuf->meshes)
		{
			if (!m || !m->vertexData.Size() || !m->indexData.Size() || !m->numIndices)
				return nullptr;
			totalSrcTris += m->numIndices / 3;
		}
		if (totalSrcTris <= 0 || totalSrcTris > kMaxSourceTriangles)
			return nullptr;

		const size_t maxSceneTris = (size_t)clamp(g_project_render_pbr_disp_max_tris, IntType(50), IntType(10000)) * 1000ULL;
		const size_t maxCacheTris = std::max<size_t>(kMaxTotalCachedTriangles, maxSceneTris * 4ULL);
		const IntType rawRes = (g_state.overrideDispRes > 0) ? g_state.overrideDispRes : g_project_render_pbr_disp_res;
		const IntType maxRes = std::clamp((int)rawRes, 8, 512);
		const IntType depthKey = (IntType)std::llround((double)effDepth * 2000.0);
		const uint64_t geomSig = ComputeGeometrySignature(srcBuf);

		auto applyBudget = [&](VertexBuffer* resBuf, size_t resTris) -> VertexBuffer* {
			if (!trackTl || g_frameDecision.contains(decKey))
				return resBuf;
			if (resBuf && resTris > 0)
			{
				if (g_frameApprovedTris > 0 && g_frameApprovedTris + resTris > maxSceneTris)
				{
					g_frameDecision.insert(decKey, -1);
					g_curFrameTlTris[g_state.currentTimelineId] += resTris;
					return nullptr;
				}
				g_frameDecision.insert(decKey, 1);
				g_frameApprovedTris += resTris;
				g_curFrameTlTris[g_state.currentTimelineId] += resTris;
			}
			else
			{
				g_frameDecision.insert(decKey, 1);
			}
			return resBuf;
		};

		DispCacheKey key{ srcBuf->id, g_state.normalSpriteId, effMode, maxRes, depthKey, effFaceMask };
		auto it = g_cache.find(key);
		if (it != g_cache.end())
		{
			DispCacheEntry& e = it.value();
			bool budgetMatches = (e.buildBudgetTris == maxSceneTris) ||
				(e.triCount <= maxSceneTris && (!e.cappedAtBudget || maxSceneTris < e.buildBudgetTris));
			if (e.mode == effMode &&
				e.maxRes == maxRes &&
				e.depthKey == depthKey &&
				e.faceMask == effFaceMask &&
				e.diffuseSpriteId == g_state.diffuseSpriteId &&
				std::abs(e.tileGridX - g_state.tileGridX) < 1e-4f &&
				std::abs(e.tileGridY - g_state.tileGridY) < 1e-4f &&
				e.geomSig == geomSig &&
				(e.noDisplacement || budgetMatches))
			{
				e.lastUsedFrame = g_frameCounter;
				VertexBuffer* hitBuf = e.noDisplacement ? nullptr : e.vbuf;
				return applyBudget(hitBuf, e.noDisplacement ? 0 : e.triCount);
			}
			QueueDeleteBuffer(e.vbuf);
			g_cache.erase(it);
		}

		SpriteImgView normView = GetSpriteImageView(g_state.normalSpriteId);
		if (!normView.valid() || !SpriteHasHeightVariation(g_state.normalSpriteId, normView))
		{
			DispCacheEntry entry;
			entry.diffuseSpriteId = g_state.diffuseSpriteId;
			entry.mode = effMode;
			entry.maxRes = maxRes;
			entry.depthKey = depthKey;
			entry.faceMask = effFaceMask;
			entry.tileGridX = g_state.tileGridX;
			entry.tileGridY = g_state.tileGridY;
			entry.geomSig = geomSig;
			entry.lastUsedFrame = g_frameCounter;
			entry.noDisplacement = true;
			g_cache.insert(key, entry);
			return applyBudget(nullptr, 0);
		}

		SpriteImgView diffView = GetSpriteImageView(g_state.diffuseSpriteId);
		bool capped = false;
		VertexBuffer* built = BuildDisplacedBuffer(srcBuf, normView, diffView, g_state, effMode, maxRes, (float)effDepth, effFaceMask, maxSceneTris, &capped);
		const size_t builtTris = built ? (size_t)(built->numIndices / 3) : 0;

		// Evict oldest entries if cache reaches entry capacity or total cached triangle budget
		auto calcCachedTris = [&]() -> size_t {
			size_t sum = 0;
			for (auto cur = g_cache.constBegin(); cur != g_cache.constEnd(); ++cur)
				sum += cur.value().triCount;
			return sum;
		};
		while (!g_cache.isEmpty() && (g_cache.size() >= kMaxCacheEntries || (builtTris > 0 && calcCachedTris() + builtTris > maxCacheTris)))
		{
			auto oldest = g_cache.begin();
			for (auto cur = g_cache.begin(); cur != g_cache.end(); ++cur)
			{
				if (cur.value().lastUsedFrame < oldest.value().lastUsedFrame)
					oldest = cur;
			}
			QueueDeleteBuffer(oldest.value().vbuf);
			g_cache.erase(oldest);
		}

		DispCacheEntry entry;
		entry.vbuf = built;
		entry.triCount = builtTris;
		entry.buildBudgetTris = maxSceneTris;
		entry.cappedAtBudget = capped;
		entry.diffuseSpriteId = g_state.diffuseSpriteId;
		entry.mode = effMode;
		entry.maxRes = maxRes;
		entry.depthKey = depthKey;
		entry.faceMask = effFaceMask;
		entry.tileGridX = g_state.tileGridX;
		entry.tileGridY = g_state.tileGridY;
		entry.geomSig = geomSig;
		entry.lastUsedFrame = g_frameCounter;
		entry.noDisplacement = (built == nullptr);
		g_cache.insert(key, entry);
		return applyBudget(built, builtTris);
	}
}
