#include "ExternalRig.hpp"
#include "Asset/VertexBuffer.hpp"
#include "Render/Vertex.hpp"
#include "Render/GraphicsApiHandler.hpp"
#include "Generated/Scripts.hpp"

#include <QRegularExpression>
#include <QSet>
#include <QStack>
#include <algorithm>
#include <array>
#include <cmath>

#ifdef _OPENMP
#include <omp.h>
#endif

namespace CppProject
{
	// Script IDs registered in Mappings.cpp for external rig actions / history
	static constexpr IntType kScriptIdRigHistory = IntType(3024);

	// Global viewport overlay & picking settings
	IntType g_ext_rig_bone_style = 0;   // 0 = Octahedron, 1 = Stick, 2 = Spheres
	RealType g_ext_rig_bone_size = 1.0; // 0.25 .. 3.0
	BoolType g_ext_rig_xray_pick = true;
	BoolType g_ext_rig_always_show = false;
	IntType g_ext_rig_hovered_tl = null_;
	QHash<IntType, IntType> g_ext_rig_selected_anim;
	QHash<IntType, IntType> g_ext_rig_import_loops;

	extern BoolType g_setting_gizmo_custom_bones;

	struct ExternalRigInstance
	{
		IntType rootTlId = 0;
		IntType modelMapId = 0;
		QVector<IntType> dynamicVbufIds;
		QVector<QVector<uint32_t>> submeshMeshStarts;
		uint64_t lastPoseHash = 0;
		BoolType hasBuiltOnce = false;
	};

	static QHash<IntType, std::shared_ptr<ExternalRigModel>> g_extRigModels; // modelMapId -> rig
	static QHash<IntType, ExternalRigInstance> g_extRigInstances;             // rootTlId -> runtime buffers
	static QHash<IntType, Matrix> g_extRigIkDeltas;                           // boneTlId -> local pre-multiply IK rotation delta
	static QHash<IntType, QVector<IntType>> g_extRigIkChainBones;             // effectorTlId -> bones controlled by it

	// History record for atomic Reset Pose / Mirror Pose / Import Animation actions
	struct ExtRigKfPoseSnapshot
	{
		StringType tlSaveId;
		RealType pos = 0.0;
		BoolType hadKfBefore = false;
		BoolType deleteOnRedo = false;
		RealType oldVals[9] = { 0, 0, 0, 0, 0, 0, 1, 1, 1 };
		RealType newVals[9] = { 0, 0, 0, 0, 0, 0, 1, 1, 1 };
		BoolType hasMorphUpdates = false;
		QMap<QString, RealType> oldMorphs;
		QMap<QString, RealType> newMorphs;
		BoolType eraseNewMorphsOnUndo = false;
	};
	struct ExtRigHistoryRecord
	{
		QVector<ExtRigKfPoseSnapshot> entries;
	};
	static QHash<IntType, ExtRigHistoryRecord> g_extRigHistoryMap;

	static constexpr double kDegToRad = 0.017453292519943295769;
	static constexpr double kRadToDeg = 57.295779513082320877;

	// =========================================================================
	// Coordinate System & Matrix Decomposition Math
	// =========================================================================
	Matrix ExtRigConvertYupMatToMineImator(const double gltfColMajor[16], double scale)
	{
		// Maps external Y-up (x, y, z) -> Mine-imator Z-up (x*scale, z*scale, y*scale).
		// CppProject::Matrix stores column-major entries m[col*4 + row], so conjugating by
		// S * P_{1<->2} swaps basis indices (1<->2) on both columns and rows and scales translation.
		Matrix out;
		const int p[3] = { 0, 2, 1 };
		for (int c = 0; c < 3; c++)
			for (int r = 0; r < 3; r++)
				out.m[c * 4 + r] = gltfColMajor[p[c] * 4 + p[r]];
		out.m[3] = out.m[7] = out.m[11] = 0.0;
		out.m[12] = gltfColMajor[12] * scale;
		out.m[13] = gltfColMajor[14] * scale;
		out.m[14] = gltfColMajor[13] * scale;
		out.m[15] = 1.0;
		return out;
	}

	Matrix ExtRigBuildGltfTRSMat(double tx, double ty, double tz, double qx, double qy, double qz, double qw, double sx, double sy, double sz)
	{
		double qlen = std::sqrt(qx * qx + qy * qy + qz * qz + qw * qw);
		if (qlen > 1e-12)
		{
			qx /= qlen; qy /= qlen; qz /= qlen; qw /= qlen;
		}
		else
		{
			qx = qy = qz = 0.0; qw = 1.0;
		}
		double xx = qx * qx, yy = qy * qy, zz = qz * qz;
		double xy = qx * qy, xz = qx * qz, yz = qy * qz;
		double wx = qw * qx, wy = qw * qy, wz = qw * qz;
		double m[16] = {
			(1.0 - 2.0 * (yy + zz)) * sx, (2.0 * (xy + wz)) * sx,       (2.0 * (xz - wy)) * sx,       0.0,
			(2.0 * (xy - wz)) * sy,       (1.0 - 2.0 * (xx + zz)) * sy, (2.0 * (yz + wx)) * sy,       0.0,
			(2.0 * (xz + wy)) * sz,       (2.0 * (yz - wx)) * sz,       (1.0 - 2.0 * (xx + yy)) * sz, 0.0,
			tx,                           ty,                           tz,                           1.0
		};
		return ExtRigConvertYupMatToMineImator(m, 16.0);
	}

	Matrix ExtRigBuildBlockbenchLocalMat(const VecType& deltaOriginMi, const VecType& rotDegYup)
	{
		// Blockbench / Three.js uses intrinsic Euler 'ZYX' = Rz * Ry * Rx in Y-up around origin.
		// Match rotatePointEulerZYX (X first, then Y, then Z) and convert to Mine-imator Z-up.
		double rx = rotDegYup.x * kDegToRad;
		double ry = rotDegYup.y * kDegToRad;
		double rz = rotDegYup.z * kDegToRad;
		double cx = std::cos(rx), sx = std::sin(rx);
		double cy = std::cos(ry), sy = std::sin(ry);
		double cz = std::cos(rz), sz = std::sin(rz);

		// Columns of Rz * Ry * Rx in Y-up:
		double r00 = cz * cy,                       r01 = cz * sy * sx - sz * cx,     r02 = cz * sy * cx + sz * sx;
		double r10 = sz * cy,                       r11 = sz * sy * sx + cz * cx,     r12 = sz * sy * cx - cz * sx;
		double r20 = -sy,                           r21 = cy * sx,                    r22 = cy * cx;
		double gm[16] = {
			r00, r10, r20, 0.0,
			r01, r11, r21, 0.0,
			r02, r12, r22, 0.0,
			deltaOriginMi.x, deltaOriginMi.z, deltaOriginMi.y, 1.0 // Note deltaOriginMi is already MI (x,y,z) -> glTF (x,z,y)
		};
		return ExtRigConvertYupMatToMineImator(gm, 1.0);
	}

	VecType ExtRigMatrixToMineImatorEuler(const Matrix& rotMat)
	{
		// Exact analytical inverse of matrix_build(0, 0, 0, rx, ry, rz, 1, 1, 1)
		// Verified against RenderFunc.cpp + Matrix.cpp:
		//   m[6]  = -sin(rx)
		//   m[2]  = sin(ry)*cos(rx),  m[10] = cos(ry)*cos(rx)
		//   m[4]  = cos(rx)*sin(rz),  m[5]  = cos(rx)*cos(rz)
		double srx = std::clamp(-rotMat.m[6], -1.0, 1.0);
		double rx = std::asin(srx);
		double crx = std::cos(rx);
		double ry = 0.0, rz = 0.0;
		if (std::abs(crx) > 1e-5)
		{
			ry = std::atan2(rotMat.m[2], rotMat.m[10]);
			rz = std::atan2(rotMat.m[4], rotMat.m[5]);
		}
		else
		{
			ry = 0.0;
			rz = std::atan2(-rotMat.m[1], rotMat.m[0]);
		}
		return VecType(rx * kRadToDeg, ry * kRadToDeg, rz * kRadToDeg);
	}

	void ExtRigDecomposeToMineImatorTRS(const Matrix& mat, VecType& outPos, VecType& outRotDeg, VecType& outSca)
	{
		outPos = VecType(mat.m[12], mat.m[13], mat.m[14]);

		double c0x = mat.m[0], c0y = mat.m[1], c0z = mat.m[2];
		double c1x = mat.m[4], c1y = mat.m[5], c1z = mat.m[6];
		double c2x = mat.m[8], c2y = mat.m[9], c2z = mat.m[10];

		double sx = std::sqrt(c0x * c0x + c0y * c0y + c0z * c0z);
		double sy = std::sqrt(c1x * c1x + c1y * c1y + c1z * c1z);
		double sz = std::sqrt(c2x * c2x + c2y * c2y + c2z * c2z);
		if (sx < 1e-7) sx = 1.0;
		if (sy < 1e-7) sy = 1.0;
		if (sz < 1e-7) sz = 1.0;

		// Handle negative determinant (reflection) by flipping X scale
		double det = c0x * (c1y * c2z - c1z * c2y)
		           - c1x * (c0y * c2z - c0z * c2y)
		           + c2x * (c0y * c1z - c0z * c1y);
		if (det < 0.0)
			sx = -sx;

		Matrix rot;
		rot.m[0] = c0x / sx; rot.m[1] = c0y / sx; rot.m[2] = c0z / sx;
		rot.m[4] = c1x / sy; rot.m[5] = c1y / sy; rot.m[6] = c1z / sy;
		rot.m[8] = c2x / sz; rot.m[9] = c2y / sz; rot.m[10] = c2z / sz;

		outRotDeg = ExtRigMatrixToMineImatorEuler(rot);
		outSca = VecType((sx < 0.0) ? -std::max(0.0001, -sx) : std::max(0.0001, sx), std::max(0.0001, sy), std::max(0.0001, sz));
	}

	QString ExtRigMakeUniqueBoneName(QHash<QString, IntType>& nameCounts, const QString& rawName, const QString& fallbackPrefix, IntType fallbackIdx)
	{
		QString base = rawName.trimmed();
		if (base.isEmpty())
			base = QString("%1_%2").arg(fallbackPrefix).arg(fallbackIdx);
		IntType count = nameCounts.value(base, 0);
		nameCounts[base] = count + 1;
		if (count == 0)
			return base;
		QString candidate = QString("%1_%2").arg(base).arg(count);
		while (nameCounts.contains(candidate))
			candidate = QString("%1_%2").arg(base).arg(++nameCounts[base]);
		nameCounts[candidate] = 1;
		return candidate;
	}

	// =========================================================================
	// Lifecycle, Registration & Queries
	// =========================================================================
	static void FreeInstanceBuffers(ExternalRigInstance& inst)
	{
		for (IntType vbufId : inst.dynamicVbufIds)
		{
			if (vbufId > 0)
				vbuffer_destroy(vbufId);
		}
		inst.dynamicVbufIds.clear();
		inst.submeshMeshStarts.clear();
		inst.lastPoseHash = 0;
		inst.hasBuiltOnce = false;
	}

	void ext_rig_register(IntType modelMapId, std::shared_ptr<ExternalRigModel> rig)
	{
		if (modelMapId == null_ || !rig)
			return;
		rig->modelMapId = modelMapId;
		g_extRigModels[modelMapId] = rig;
	}

	void ext_rig_free_model(IntType modelMapId)
	{
		if (modelMapId == null_)
			return;
		auto it = g_extRigModels.find(modelMapId);
		if (it != g_extRigModels.end())
		{
			if (it.value())
			{
				for (ExtRigBone& b : it.value()->bones)
				{
					for (auto vit = b.rigidVbufMap.begin(); vit != b.rigidVbufMap.end(); ++vit)
					{
						if (vit.value() > 0)
							vbuffer_destroy(vit.value());
					}
					b.rigidVbufMap.clear();
				}
			}
			g_extRigModels.erase(it);
		}
		QVector<IntType> toRemove;
		for (auto iit = g_extRigInstances.begin(); iit != g_extRigInstances.end(); ++iit)
		{
			if (iit.value().modelMapId == modelMapId)
			{
				FreeInstanceBuffers(iit.value());
				toRemove.append(iit.key());
			}
		}
		for (IntType tlId : toRemove)
			g_extRigInstances.remove(tlId);
	}

	void ext_rig_free_timeline(IntType tlId)
	{
		auto it = g_extRigInstances.find(tlId);
		if (it != g_extRigInstances.end())
		{
			FreeInstanceBuffers(it.value());
			g_extRigInstances.erase(it);
		}
		g_extRigIkDeltas.remove(tlId);
		if (g_extRigIkChainBones.contains(tlId))
		{
			const QVector<IntType> controlled = g_extRigIkChainBones.take(tlId);
			for (IntType bt : controlled)
			{
				g_extRigIkDeltas.remove(bt);
				if (bt > 0 && instance_exists(bt))
					ObjType(obj_timeline, bt)->update_matrix = true;
			}
		}
		g_ext_rig_selected_anim.remove(tlId);
		g_ext_rig_import_loops.remove(tlId);
		if (g_ext_rig_hovered_tl == tlId)
			g_ext_rig_hovered_tl = null_;
	}

	void ext_rig_on_history_destroy(IntType histId)
	{
		g_extRigHistoryMap.remove(histId);
	}

	void ext_rig_clear_all()
	{
		for (auto it = g_extRigInstances.begin(); it != g_extRigInstances.end(); ++it)
			FreeInstanceBuffers(it.value());
		g_extRigInstances.clear();
		g_extRigIkDeltas.clear();
		g_extRigIkChainBones.clear();

		for (auto it = g_extRigModels.begin(); it != g_extRigModels.end(); ++it)
		{
			if (it.value())
			{
				for (ExtRigBone& b : it.value()->bones)
				{
					for (auto vit = b.rigidVbufMap.begin(); vit != b.rigidVbufMap.end(); ++vit)
					{
						if (vit.value() > 0)
							vbuffer_destroy(vit.value());
					}
					b.rigidVbufMap.clear();
				}
			}
		}
		g_extRigModels.clear();
		g_extRigHistoryMap.clear();
		g_ext_rig_selected_anim.clear();
		g_ext_rig_import_loops.clear();
		g_ext_rig_hovered_tl = null_;
	}

	std::shared_ptr<ExternalRigModel> ext_rig_get_model_by_map(IntType modelMapId)
	{
		if (modelMapId == null_)
			return nullptr;
		return g_extRigModels.value(modelMapId, nullptr);
	}

	std::shared_ptr<ExternalRigModel> ext_rig_get_model_for_temp(VarType tempId)
	{
		if (tempId == null_ || !instance_exists(tempId))
			return nullptr;
		if (idVar(tempId, type) != e_temp_type_MODEL || idVar(tempId, model_file) != null_)
			return nullptr;
		VarType mdl = idVar(tempId, model);
		if (mdl == null_ || !instance_exists(mdl))
			return nullptr;
		IntType bmap = idInt(mdl, model_block_map);
		return ext_rig_get_model_by_map(bmap);
	}

	IntType ext_rig_get_root_tl(IntType tlId)
	{
		if (tlId == null_ || !instance_exists(tlId))
			return null_;
		obj_timeline* tlObj = FindSubAssetOpt(obj_timeline, Object, tlId);
		if (!tlObj)
			return null_;
		if (tlObj->type == e_tl_type_MODEL)
			return ext_rig_temp_has_rig(tlObj->temp) ? tlId : null_;
		if (tlObj->type == e_tl_type_BODYPART && tlObj->part_of != null_ && instance_exists(tlObj->part_of))
		{
			IntType root = (IntType)tlObj->part_of;
			obj_timeline* rootObj = FindSubAssetOpt(obj_timeline, Object, root);
			if (rootObj && rootObj->type == e_tl_type_MODEL && ext_rig_temp_has_rig(rootObj->temp))
				return root;
		}
		return null_;
	}

	std::shared_ptr<ExternalRigModel> ext_rig_get_model_for_tl(IntType tlId)
	{
		IntType root = ext_rig_get_root_tl(tlId);
		if (root == null_)
			return nullptr;
		return ext_rig_get_model_for_temp(ObjType(obj_timeline, root)->temp);
	}

	BoolType ext_rig_temp_has_rig(VarType tempId)
	{
		return ext_rig_get_model_for_temp(tempId) != nullptr;
	}

	BoolType ext_rig_tl_has_rig(IntType tlId)
	{
		return ext_rig_get_root_tl(tlId) != null_;
	}

	BoolType ext_rig_is_bone_tl(IntType tlId)
	{
		if (tlId == null_ || !instance_exists(tlId))
			return false;
		obj_timeline* tlObj = FindSubAssetOpt(obj_timeline, Object, tlId);
		if (!tlObj || tlObj->type != e_tl_type_BODYPART || tlObj->model_part != null_ || tlObj->part_of == null_)
			return false;
		return ext_rig_temp_has_rig(tlObj->temp);
	}

	BoolType ext_rig_temp_has_bone_name(VarType tempId, const QString& boneName)
	{
		auto rig = ext_rig_get_model_for_temp(tempId);
		if (!rig)
			return false;
		return rig->boneNameToIndex.contains(boneName);
	}

	BoolType ext_rig_get_bone_rest_matrix(IntType tlId, MatrixType& outRestMat)
	{
		if (!ext_rig_is_bone_tl(tlId))
			return false;
		obj_timeline* tlObj = ObjType(obj_timeline, tlId);
		auto rig = ext_rig_get_model_for_temp(tlObj->temp);
		if (!rig)
			return false;
		const QString bname = tlObj->model_part_name.Str().QStr();
		auto it = rig->boneNameToIndex.constFind(bname);
		if (it == rig->boneNameToIndex.constEnd())
			return false;
		outRestMat = MatrixType(rig->bones[it.value()].restLocal);
		return true;
	}

	void ext_rig_get_morph_weights_for_tl(IntType rootTlId, QVector<RealType>& outWeights)
	{
		outWeights.clear();
		auto rig = ext_rig_get_model_for_tl(rootTlId);
		if (!rig || rig->morphTargets.isEmpty())
			return;
		QStringList names;
		QVector<RealType> defaults;
		names.reserve(rig->morphTargets.size());
		defaults.reserve(rig->morphTargets.size());
		for (const ExtRigMorphTarget& mt : rig->morphTargets)
		{
			names.append(mt.name);
			defaults.append(mt.defaultWeight);
		}
		tl_ext_get_morph_weights(rootTlId, names, defaults, outWeights);
	}

	// =========================================================================
	// Custom Model Inverse Kinematics (2-bone analytic + N-bone FABRIK)
	// =========================================================================
	struct IkQuat
	{
		double x = 0.0, y = 0.0, z = 0.0, w = 1.0;
	};

	static double MatDet3x3(const Matrix& m)
	{
		double a00 = m.m[0], a01 = m.m[4], a02 = m.m[8];
		double a10 = m.m[1], a11 = m.m[5], a12 = m.m[9];
		double a20 = m.m[2], a21 = m.m[6], a22 = m.m[10];
		return a00 * (a11 * a22 - a12 * a21)
		     - a01 * (a10 * a22 - a12 * a20)
		     + a02 * (a10 * a21 - a11 * a20);
	}

	static Matrix MatLinearOnly(const Matrix& m)
	{
		Matrix out = m;
		out.m[3] = 0.0; out.m[7] = 0.0; out.m[11] = 0.0;
		out.m[12] = 0.0; out.m[13] = 0.0; out.m[14] = 0.0;
		out.m[15] = 1.0;
		return out;
	}

	static BoolType MatsDiffer(const Matrix& a, const Matrix& b)
	{
		for (int i = 0; i < 16; i++)
		{
			if (std::abs((double)a.m[i] - (double)b.m[i]) > 1e-4)
				return true;
		}
		return false;
	}

	static IkQuat QuatNormalize(IkQuat q)
	{
		double len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
		if (len > 1e-12)
		{
			q.x /= len; q.y /= len; q.z /= len; q.w /= len;
			return q;
		}
		return IkQuat{ 0.0, 0.0, 0.0, 1.0 };
	}

	static IkQuat QuatMul(const IkQuat& a, const IkQuat& b)
	{
		return IkQuat{
			a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
			a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
			a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
			a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z
		};
	}

	static IkQuat QuatFromAxisAngle(const VecType& axisUnit, double angleRad)
	{
		double half = angleRad * 0.5;
		double s = std::sin(half);
		return QuatNormalize(IkQuat{ axisUnit.x * s, axisUnit.y * s, axisUnit.z * s, std::cos(half) });
	}

	static IkQuat QuatFromTo(const VecType& fromUnit, const VecType& toUnit)
	{
		double d = std::clamp(vec3_dot(fromUnit, toUnit), -1.0, 1.0);
		if (d > 0.999995)
			return IkQuat{ 0.0, 0.0, 0.0, 1.0 };
		if (d < -0.9999)
		{
			VecType ortho = (std::abs((double)fromUnit.x) < 0.9) ? VecType(1.0, 0.0, 0.0) : VecType(0.0, 1.0, 0.0);
			VecType perp = vec3_normalize(vec3_cross(fromUnit, ortho));
			return QuatNormalize(IkQuat{ perp.x, perp.y, perp.z, 0.0 });
		}
		VecType c = vec3_cross(fromUnit, toUnit);
		return QuatNormalize(IkQuat{ c.x, c.y, c.z, 1.0 + d });
	}

	static IkQuat QuatSlerp(const IkQuat& a, IkQuat b, double t)
	{
		t = std::clamp(t, 0.0, 1.0);
		double dot = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
		if (dot < 0.0)
		{
			b.x = -b.x; b.y = -b.y; b.z = -b.z; b.w = -b.w;
			dot = -dot;
		}
		if (dot > 0.9995)
		{
			return QuatNormalize(IkQuat{
				a.x + t * (b.x - a.x),
				a.y + t * (b.y - a.y),
				a.z + t * (b.z - a.z),
				a.w + t * (b.w - a.w)
			});
		}
		double theta0 = std::acos(std::clamp(dot, -1.0, 1.0));
		double theta = theta0 * t;
		double sinTheta0 = std::sin(theta0);
		double s0 = std::cos(theta) - dot * std::sin(theta) / sinTheta0;
		double s1 = std::sin(theta) / sinTheta0;
		return QuatNormalize(IkQuat{
			s0 * a.x + s1 * b.x,
			s0 * a.y + s1 * b.y,
			s0 * a.z + s1 * b.z,
			s0 * a.w + s1 * b.w
		});
	}

	static Matrix MatrixFromQuat(const IkQuat& q)
	{
		double xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
		double xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
		double wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
		return Matrix(
			1.0 - 2.0 * (yy + zz), 2.0 * (xy - wz),       2.0 * (xz + wy),       0.0,
			2.0 * (xy + wz),       1.0 - 2.0 * (xx + zz), 2.0 * (yz - wx),       0.0,
			2.0 * (xz - wy),       2.0 * (yz + wx),       1.0 - 2.0 * (xx + yy), 0.0,
			0.0,                   0.0,                   0.0,                   1.0
		);
	}

	static VecType RotateVecRodrigues(const VecType& v, const VecType& axisUnit, double angleRad)
	{
		double c = std::cos(angleRad);
		double s = std::sin(angleRad);
		VecType kxv = vec3_cross(axisUnit, v);
		double kdv = vec3_dot(axisUnit, v);
		return VecType(
			v.x * c + kxv.x * s + axisUnit.x * kdv * (1.0 - c),
			v.y * c + kxv.y * s + axisUnit.y * kdv * (1.0 - c),
			v.z * c + kxv.z * s + axisUnit.z * kdv * (1.0 - c)
		);
	}

	BoolType ext_rig_supports_ik(IntType tlId)
	{
		return ext_rig_is_bone_tl(tlId);
	}

	static inline VecType TransformPoint3(const Matrix& M, const VecType& p)
	{
		return VecType(
			M.m[0] * p.x + M.m[4] * p.y + M.m[8] * p.z + M.m[12],
			M.m[1] * p.x + M.m[5] * p.y + M.m[9] * p.z + M.m[13],
			M.m[2] * p.x + M.m[6] * p.y + M.m[10] * p.z + M.m[14]
		);
	}

	static inline VecType TransformDir3(const Matrix& M, const VecType& d)
	{
		return VecType(
			M.m[0] * d.x + M.m[4] * d.y + M.m[8] * d.z,
			M.m[1] * d.x + M.m[5] * d.y + M.m[9] * d.z,
			M.m[2] * d.x + M.m[6] * d.y + M.m[10] * d.z
		);
	}

	static bool IsBoneOwnedByOtherIkChain(IntType boneTl, IntType excludeKeyTl)
	{
		for (auto it = g_extRigIkChainBones.constBegin(); it != g_extRigIkChainBones.constEnd(); ++it)
		{
			if (it.key() != excludeKeyTl && it.value().contains(boneTl))
				return true;
		}
		return false;
	}

	void ext_rig_clear_bone_ik(IntType boneTlId)
	{
		if (g_extRigIkChainBones.contains(boneTlId))
		{
			const QVector<IntType> old = g_extRigIkChainBones.take(boneTlId);
			for (IntType bt : old)
			{
				if (!IsBoneOwnedByOtherIkChain(bt, boneTlId))
					g_extRigIkDeltas.remove(bt);
			}
		}
		if (!IsBoneOwnedByOtherIkChain(boneTlId, boneTlId))
			g_extRigIkDeltas.remove(boneTlId);
	}

	BoolType ext_rig_get_bone_ik_delta(IntType boneTlId, MatrixType& outDeltaMat)
	{
		auto it = g_extRigIkDeltas.constFind(boneTlId);
		if (it == g_extRigIkDeltas.constEnd())
			return false;
		outDeltaMat = MatrixType(it.value());
		return true;
	}

	static VecType ComputeBendBoneLocalTip(IntType parentTl, IntType bendTl, const Matrix& parentPre, const Matrix& bendPre)
	{
		obj_timeline* bendObj = ObjType(obj_timeline, bendTl);
		if (!bendObj)
			return VecType(0.0, 0.0, 4.0);

		const Matrix invBend = (std::abs(MatDet3x3(bendPre)) > 1e-8) ? bendPre.GetInversed() : Matrix::Identity();
		const VecType bendOrigin(bendPre.m[12], bendPre.m[13], bendPre.m[14]);
		const Matrix bendCur = bendObj->matrix_render.matrix;
		const Matrix invBendCur = (std::abs(MatDet3x3(bendCur)) > 1e-8) ? bendCur.GetInversed() : invBend;
		const VecType bendCurOrigin(bendCur.m[12], bendCur.m[13], bendCur.m[14]);

		// 1. Prefer a child bodypart timeline's joint origin (e.g. Hand under Forearm, Foot under Shin).
		// Invert with bendCur (post-IK) so the resulting localTip is invariant across IK iterations,
		// and prefer primary non-twist children over intermediate twist helper bones.
		if (ds_list_valid(bendObj->tree_list))
		{
			VecType bestPrimaryTip(0.0, 0.0, 0.0);
			double bestPrimaryDist = 0.0;
			VecType bestAnyTip(0.0, 0.0, 0.0);
			double bestAnyDist = 0.0;
			for (IntType c = 0; c < ds_list_size(bendObj->tree_list); c++)
			{
				IntType childTl = (IntType)DsList(bendObj->tree_list).Value(c);
				if (childTl <= 0 || !instance_exists(childTl))
					continue;
				obj_timeline* childObj = ObjType(obj_timeline, childTl);
				if (!childObj || childObj->type != e_tl_type_BODYPART)
					continue;
				if (bendObj->part_of != null_ && childObj->part_of != bendObj->part_of)
					continue;
				Matrix childMat = childObj->matrix_parent_pre_ik.matrix;
				VecType childOrigin(childMat.m[12], childMat.m[13], childMat.m[14]);
				double dist = vec3_length(vec3_sub(childOrigin, bendCurOrigin));
				if (dist > 1e-3)
				{
					VecType localChild = TransformPoint3(invBendCur, childOrigin);
					if (dist > bestAnyDist)
					{
						bestAnyDist = dist;
						bestAnyTip = localChild;
					}
					QString cname = childObj->model_part_name.Str().QStr().toLower();
					if (cname.isEmpty())
						cname = childObj->display_name.Str().QStr().toLower();
					bool isTwistHelper = cname.contains("twist") || cname.contains("roll") || cname.contains("helper");
					if (!isTwistHelper && dist > bestPrimaryDist)
					{
						bestPrimaryDist = dist;
						bestPrimaryTip = localChild;
					}
				}
			}
			if (bestPrimaryDist > 1e-3)
				return bestPrimaryTip;
			if (bestAnyDist > 1e-3)
				return bestAnyTip;
		}

		// 2. ExternalRig precomputed bone localTip
		if (ext_rig_is_bone_tl(bendTl))
		{
			auto rig = ext_rig_get_model_for_tl(bendTl);
			if (rig)
			{
				const QString bName = bendObj->model_part_name.Str().QStr();
				auto bIt = rig->boneNameToIndex.constFind(bName);
				if (bIt != rig->boneNameToIndex.constEnd() && vec3_length(rig->bones[bIt.value()].localTip) > 1e-3)
					return rig->bones[bIt.value()].localTip;
			}
		}

		// 3. Native .mimodel obj_model_part bounds
		if (bendObj->model_part != null_ && instance_exists(bendObj->model_part))
		{
			obj_model_part* mp = ObjType(obj_model_part, bendObj->model_part);
			if (mp)
			{
				VecType bMin = mp->bounds_start;
				VecType bMax = mp->bounds_end;
				if (bMax.x >= bMin.x && bMax.y >= bMin.y && bMax.z >= bMin.z)
				{
					VecType center(
						((double)bMin.x + (double)bMax.x) * 0.5,
						((double)bMin.y + (double)bMax.y) * 0.5,
						((double)bMin.z + (double)bMax.z) * 0.5
					);
					double ax = std::abs((double)center.x);
					double ay = std::abs((double)center.y);
					double az = std::abs((double)center.z);
					VecType tip = center;
					if (az >= ax && az >= ay && az > 1e-3)
						tip.z = (center.z >= 0.0) ? bMax.z : bMin.z;
					else if (ay >= ax && ay >= az && ay > 1e-3)
						tip.y = (center.y >= 0.0) ? bMax.y : bMin.y;
					else if (ax > 1e-3)
						tip.x = (center.x >= 0.0) ? bMax.x : bMin.x;
					else
					{
						double sx = (double)bMax.x - (double)bMin.x;
						double sy = (double)bMax.y - (double)bMin.y;
						double sz = (double)bMax.z - (double)bMin.z;
						if (sz >= sx && sz >= sy && sz > 1e-3)
							tip = VecType(0.0, 0.0, -sz);
						else if (sy >= sx && sy > 1e-3)
							tip = VecType(0.0, sy, 0.0);
						else if (sx > 1e-3)
							tip = VecType(sx, 0.0, 0.0);
					}
					if (vec3_length(tip) > 1e-3)
						return tip;
				}
			}
		}

		// 4. Fallback: continue along the upper limb segment length in bend bone's local space
		VecType parentOrigin(parentPre.m[12], parentPre.m[13], parentPre.m[14]);
		VecType upperWorld = vec3_sub(bendOrigin, parentOrigin);
		if (vec3_length(upperWorld) > 1e-3 && std::abs(MatDet3x3(bendPre)) > 1e-8)
		{
			VecType localTip = TransformDir3(invBend, upperWorld);
			if (vec3_length(localTip) > 1e-3)
				return localTip;
		}
		return VecType(0.0, 0.0, -4.0);
	}

	static VecType ChooseDefaultBendDir(const Matrix& rootMat, const VecType& A, const VecType& midJ, const VecType& endJ, const VecType& axisDir, bool hasPole, const VecType& polePos)
	{
		if (hasPole)
		{
			VecType poleHint = vec3_sub(polePos, A);
			VecType poleOrtho = vec3_sub(poleHint, vec3_mul(axisDir, vec3_dot(poleHint, axisDir)));
			if (vec3_length(poleOrtho) > 1e-4)
				return vec3_normalize(poleOrtho);
		}

		// Preserve existing pre-bend plane when limb is not collinear
		VecType restAxis = vec3_sub(endJ, A);
		double restLen = vec3_length(restAxis);
		if (restLen > 1e-4)
		{
			VecType restDir = vec3_mul(restAxis, 1.0 / restLen);
			VecType midOff = vec3_sub(midJ, A);
			VecType restBend = vec3_sub(midOff, vec3_mul(restDir, vec3_dot(midOff, restDir)));
			if (vec3_length(restBend) > 1e-3)
			{
				VecType ortho = vec3_sub(restBend, vec3_mul(axisDir, vec3_dot(restBend, axisDir)));
				if (vec3_length(ortho) > 1e-4)
					return vec3_normalize(ortho);
			}
		}

		// Otherwise derive a stable hint from the parent bone's local forward (+Y) or side (+X) axis
		Matrix rootLin = MatLinearOnly(rootMat);
		const VecType localCandidates[3] = {
			VecType(0.0, 1.0, 0.0),
			VecType(1.0, 0.0, 0.0),
			VecType(0.0, 0.0, 1.0)
		};
		for (int c = 0; c < 3; c++)
		{
			VecType worldHint = rootLin * localCandidates[c];
			VecType ortho = vec3_sub(worldHint, vec3_mul(axisDir, vec3_dot(worldHint, axisDir)));
			if (vec3_length(ortho) > 1e-4)
				return vec3_normalize(ortho);
		}

		VecType worldFwd = (std::abs((double)axisDir.y) < 0.9) ? VecType(0.0, 1.0, 0.0) : VecType(1.0, 0.0, 0.0);
		VecType side = vec3_cross(worldFwd, axisDir);
		return vec3_normalize(vec3_cross(axisDir, side));
	}

	static BoolType SolveCustomBendIkImpl(ScopeAny self, IntType parentTl, IntType bendTl, IntType targetSourceTl)
	{
		(void)self;
		if (parentTl <= 0 || bendTl <= 0 || targetSourceTl <= 0 ||
		    !instance_exists(parentTl) || !instance_exists(bendTl) || !instance_exists(targetSourceTl))
			return false;

		obj_timeline* parentObj = ObjType(obj_timeline, parentTl);
		obj_timeline* bendObj = ObjType(obj_timeline, bendTl);
		obj_timeline* srcObj = ObjType(obj_timeline, targetSourceTl);
		if (!parentObj || !bendObj || !srcObj)
			return false;

		VarType targetVar = srcObj->value.Value(e_value_IK_TARGET);
		RealType blend = std::clamp((double)srcObj->value.Value(e_value_IK_BLEND).ToReal(), 0.0, 1.0);
		if (targetVar == null_ || !instance_exists(targetVar) || blend <= 1e-4)
		{
			if (g_extRigIkChainBones.contains(targetSourceTl))
			{
				const QVector<IntType> prevBones = g_extRigIkChainBones.take(targetSourceTl);
				for (IntType bt : prevBones)
				{
					if (!IsBoneOwnedByOtherIkChain(bt, targetSourceTl) && g_extRigIkDeltas.remove(bt) > 0 && bt > 0 && instance_exists(bt))
						ObjType(obj_timeline, bt)->update_matrix = true;
				}
			}
			else if (!IsBoneOwnedByOtherIkChain(targetSourceTl, targetSourceTl) && g_extRigIkDeltas.remove(targetSourceTl) > 0)
			{
				srcObj->update_matrix = true;
			}
			if (!IsBoneOwnedByOtherIkChain(parentTl, targetSourceTl) && g_extRigIkDeltas.remove(parentTl) > 0)
				parentObj->update_matrix = true;
			if (!IsBoneOwnedByOtherIkChain(bendTl, targetSourceTl) && g_extRigIkDeltas.remove(bendTl) > 0)
				bendObj->update_matrix = true;
			return true;
		}

		// Build top-to-bottom path from parentTl down to bendTl (typically [parentTl, bendTl])
		QVector<IntType> pathRev;
		IntType cur = bendTl;
		bool reachedParent = false;
		for (int guard = 0; guard < 16 && cur > 0 && instance_exists(cur); guard++)
		{
			pathRev.append(cur);
			if (cur == parentTl)
			{
				reachedParent = true;
				break;
			}
			VarType pVar = ObjType(obj_timeline, cur)->parent;
			if (pVar == null_ || !instance_exists(pVar) || (global::_app && pVar == global::_app->id))
				break;
			cur = (IntType)pVar;
		}
		if (!reachedParent || pathRev.size() < 2)
			return false;

		const int pathLen = pathRev.size();
		QVector<IntType> path(pathLen);
		for (int i = 0; i < pathLen; i++)
			path[i] = pathRev[pathLen - 1 - i];

		// Reconstruct idempotent pre-IK world transforms along path [parentTl .. bendTl]
		QVector<Matrix> pathPre(pathLen);
		QVector<Matrix> pathRel(pathLen, Matrix::Identity());
		QVector<bool> pathRelValid(pathLen, false);
		pathPre[0] = ObjType(obj_timeline, path[0])->matrix_parent_pre_ik.matrix;
		for (int i = 1; i < pathLen; i++)
		{
			Matrix curParent = ObjType(obj_timeline, path[i - 1])->matrix_render.matrix;
			Matrix curPre = ObjType(obj_timeline, path[i])->matrix_parent_pre_ik.matrix;
			if (std::abs(MatDet3x3(curParent)) > 1e-8)
			{
				pathRel[i] = curPre * curParent.GetInversed();
				pathRelValid[i] = true;
				pathPre[i] = pathRel[i] * pathPre[i - 1];
			}
			else
			{
				pathPre[i] = curPre;
			}
		}

		// Collapse any spacer nodes between parentTl and bendTl into the rigid upper segment
		const Matrix M_pre0 = pathPre[0];
		const Matrix M_pre1 = pathPre[pathLen - 1];
		Matrix relBendFromParent = Matrix::Identity();
		bool relBendValid = false;
		if (std::abs(MatDet3x3(M_pre0)) > 1e-8)
		{
			relBendFromParent = M_pre1 * M_pre0.GetInversed();
			relBendValid = true;
		}

		// Clear deltas on previously controlled bones no longer in [parentTl, bendTl]
		const QVector<IntType> bones = { parentTl, bendTl };
		if (g_extRigIkChainBones.contains(targetSourceTl))
		{
			const QVector<IntType> oldBones = g_extRigIkChainBones.value(targetSourceTl);
			for (IntType obt : oldBones)
			{
				if (!bones.contains(obt) && !IsBoneOwnedByOtherIkChain(obt, targetSourceTl) && g_extRigIkDeltas.remove(obt) > 0 && obt > 0 && instance_exists(obt))
					ObjType(obj_timeline, obt)->update_matrix = true;
			}
		}
		g_extRigIkChainBones[targetSourceTl] = bones;

		const VecType effLocalTip = ComputeBendBoneLocalTip(parentTl, bendTl, M_pre0, M_pre1);
		VecType J[3];
		J[0] = VecType(M_pre0.m[12], M_pre0.m[13], M_pre0.m[14]);
		J[1] = VecType(M_pre1.m[12], M_pre1.m[13], M_pre1.m[14]);
		J[2] = TransformPoint3(M_pre1, effLocalTip);

		VecType localNext[2];
		localNext[0] = (std::abs(MatDet3x3(M_pre0)) > 1e-8) ? TransformPoint3(M_pre0.GetInversed(), J[1]) : VecType(0.0, 0.0, 0.0);
		localNext[1] = effLocalTip;

		const double L1 = vec3_length(vec3_sub(J[1], J[0]));
		const double L2 = vec3_length(vec3_sub(J[2], J[1]));

		// Target, Pole Target, and Angle Offset (read from targetSourceTl)
		obj_timeline* targetObj = ObjType(obj_timeline, (IntType)targetVar);
		VecType targetPos = J[2];
		if (targetObj)
		{
			if (targetObj->world_pos.IsArray())
				targetPos = VecType(targetObj->world_pos.Value(X_), targetObj->world_pos.Value(Y_), targetObj->world_pos.Value(Z_));
			else
				targetPos = VecType(targetObj->matrix_render.matrix.m[12], targetObj->matrix_render.matrix.m[13], targetObj->matrix_render.matrix.m[14]);
		}

		VarType poleVar = srcObj->value.Value(e_value_IK_TARGET_ANGLE);
		bool hasPole = (poleVar != null_ && instance_exists(poleVar));
		VecType polePos(0.0, 0.0, 0.0);
		if (hasPole)
		{
			obj_timeline* poleObj = ObjType(obj_timeline, (IntType)poleVar);
			if (poleObj)
			{
				if (poleObj->world_pos.IsArray())
					polePos = VecType(poleObj->world_pos.Value(X_), poleObj->world_pos.Value(Y_), poleObj->world_pos.Value(Z_));
				else
					polePos = VecType(poleObj->matrix_render.matrix.m[12], poleObj->matrix_render.matrix.m[13], poleObj->matrix_render.matrix.m[14]);
			}
			else
				hasPole = false;
		}
		const double angleOffsetRad = (double)srcObj->value.Value(e_value_IK_ANGLE_OFFSET).ToReal() * kDegToRad;

		extern void tl_ext_get_custom_bend_limits(IntType parentTl, VecType& outAxis, VecType& outMin, VecType& outMax, VecType& outInvert);
		VecType bendAxis, bendMin, bendMax, bendInvert;
		tl_ext_get_custom_bend_limits(parentTl, bendAxis, bendMin, bendMax, bendInvert);

		double maxAllowedBendDeg = 0.0;
		int enabledAxisCount = 0;
		int singleAxis = -1;
		for (int a = 0; a < 3; a++)
		{
			if (!bendAxis.Real(a))
				continue;
			enabledAxisCount++;
			singleAxis = a;
			maxAllowedBendDeg = std::max(maxAllowedBendDeg, std::max(std::abs((double)bendMin.Real(a)), std::abs((double)bendMax.Real(a))));
		}
		maxAllowedBendDeg = std::clamp(maxAllowedBendDeg, 0.0, 180.0);

		VecType P[3] = { J[0], J[1], J[2] };
		VecType bendDir(0.0, 1.0, 0.0);
		if (L1 > 1e-4 && L2 > 1e-4)
		{
			VecType A = J[0];
			VecType toT = vec3_sub(targetPos, A);
			double dist = vec3_length(toT);
			VecType axisDir = (dist > 1e-4)
				? vec3_mul(toT, 1.0 / dist)
				: (vec3_length(vec3_sub(J[2], A)) > 1e-4 ? vec3_normalize(vec3_sub(J[2], A)) : VecType(0.0, 0.0, -1.0));

			double geomMinReach = std::abs(L1 - L2) + 1e-4;
			double limitMinReach = std::sqrt(std::max(0.0, L1 * L1 + L2 * L2 + 2.0 * L1 * L2 * std::cos(maxAllowedBendDeg * kDegToRad)));
			double minReach = std::max(geomMinReach, limitMinReach);
			double maxReach = std::max(minReach + 1e-4, L1 + L2 - 1e-4);
			double d = std::clamp(dist, minReach, maxReach);

			double cosA = std::clamp((L1 * L1 + d * d - L2 * L2) / (2.0 * L1 * d), -1.0, 1.0);
			double sinA = std::sqrt(std::max(0.0, 1.0 - cosA * cosA));

			bendDir = ChooseDefaultBendDir(M_pre0, A, J[1], J[2], axisDir, hasPole, polePos);
			if (!hasPole && enabledAxisCount == 1 && singleAxis >= 0 && maxAllowedBendDeg > 1e-3)
			{
				// Orient the bend plane to match the allowed single-axis hinge direction
				double sampleDeg = 0.0;
				double lo = bendMin.Real(singleAxis);
				double hi = bendMax.Real(singleAxis);
				if (std::abs(hi) >= std::abs(lo) && hi > 1e-3)
					sampleDeg = std::min(hi, 30.0);
				else if (lo < -1e-3)
					sampleDeg = std::max(lo, -30.0);
				if (bendInvert.Real(singleAxis))
					sampleDeg = -sampleDeg;
				if (std::abs(sampleDeg) > 1e-3)
				{
					double rx = (singleAxis == 0) ? sampleDeg : 0.0;
					double ry = (singleAxis == 1) ? sampleDeg : 0.0;
					double rz = (singleAxis == 2) ? sampleDeg : 0.0;
					Matrix sampleLocal = matrix_build(0.0, 0.0, 0.0, rx, ry, rz, 1.0, 1.0, 1.0).matrix;
					VecType sampleTipW = TransformPoint3(M_pre1, TransformDir3(sampleLocal, localNext[1]));
					VecType origTipW = J[2];
					// Elbow shifts opposite to tip swing to keep tip aimed along axisDir
					VecType swingDir = vec3_sub(origTipW, sampleTipW);
					VecType proj = vec3_sub(swingDir, vec3_mul(axisDir, vec3_dot(swingDir, axisDir)));
					if (vec3_length(proj) > 1e-5)
						bendDir = vec3_normalize(proj);
				}
			}
			if (std::abs(angleOffsetRad) > 1e-5)
				bendDir = vec3_normalize(RotateVecRodrigues(bendDir, axisDir, angleOffsetRad));

			P[0] = A;
			P[1] = vec3_add(A, vec3_add(vec3_mul(axisDir, L1 * cosA), vec3_mul(bendDir, L1 * sinA)));
			P[2] = vec3_add(A, vec3_mul(axisDir, d));
		}
		else if (L2 > 1e-4)
		{
			// Co-located pivot (L1 ~ 0): aim bend bone directly at target
			VecType diff = vec3_sub(targetPos, J[1]);
			double d = vec3_length(diff);
			VecType dir = (d > 1e-4) ? vec3_mul(diff, 1.0 / d) : vec3_normalize(vec3_sub(J[2], J[1]));
			P[0] = J[0];
			P[1] = J[1];
			P[2] = vec3_add(J[1], vec3_mul(dir, L2));
		}

		// For single-axis hinge constraints (e.g. knee/elbow with only X, Y, or Z enabled),
		// determine the exact local hinge axis in Mine-imator's rotation convention so parentTl
		// twists to align bendTl's hinge normal with the IK triangle plane, and bendTl rotates
		// purely around that single axis within [hingeLo, hingeHi].
		bool useSingleAxisHinge = (enabledAxisCount == 1 && singleAxis >= 0 && L1 > 1e-4 && L2 > 1e-4 && vec3_length(localNext[1]) > 1e-5);
		VecType effHingeLocal(1.0, 0.0, 0.0);
		VecType triNormal(0.0, 0.0, 1.0);
		double hingeLo = -180.0;
		double hingeHi = 180.0;
		if (useSingleAxisHinge)
		{
			VecType u0 = vec3_normalize(localNext[1]);
			double rx1 = (singleAxis == 0) ? 1.0 : 0.0;
			double ry1 = (singleAxis == 1) ? 1.0 : 0.0;
			double rz1 = (singleAxis == 2) ? 1.0 : 0.0;
			Matrix rot1 = matrix_build(0.0, 0.0, 0.0, rx1, ry1, rz1, 1.0, 1.0, 1.0).matrix;
			VecType uPlus = vec3_normalize(TransformDir3(rot1, u0));
			VecType hCross = vec3_cross(u0, uPlus);
			if (vec3_length(hCross) > 1e-5)
			{
				effHingeLocal = vec3_normalize(hCross);
				hingeLo = bendMin.Real(singleAxis);
				hingeHi = bendMax.Real(singleAxis);
				if (bendInvert.Real(singleAxis))
				{
					double tLo = -hingeHi;
					double tHi = -hingeLo;
					hingeLo = tLo;
					hingeHi = tHi;
				}
				VecType triUpper = vec3_normalize(vec3_sub(P[1], P[0]));
				VecType triLower = vec3_normalize(vec3_sub(P[2], P[1]));
				VecType tCross = vec3_cross(triUpper, triLower);
				if (vec3_length(tCross) < 1e-5)
					tCross = vec3_cross(triUpper, bendDir);
				if (vec3_length(tCross) > 1e-5)
					triNormal = vec3_normalize(tCross);
				else
					useSingleAxisHinge = false;
			}
			else
			{
				useSingleAxisHinge = false;
			}
		}

		// Compute local pre-multiply deltas for [parentTl, bendTl]
		BoolType anyChanged = false;
		Matrix solvedParentWorld = M_pre0;
		const double segLen[2] = { L1, L2 };
		for (int i = 0; i < 2; i++)
		{
			Matrix W_cur = (i == 0) ? M_pre0 : (relBendValid ? (relBendFromParent * solvedParentWorld) : M_pre1);
			Matrix Delta = Matrix::Identity();
			if (segLen[i] > 1e-4 && std::abs(MatDet3x3(W_cur)) > 1e-8)
			{
				VecType curOrigin(W_cur.m[12], W_cur.m[13], W_cur.m[14]);
				VecType curDir = TransformDir3(W_cur, localNext[i]);
				VecType goalDir = vec3_sub(P[i + 1], curOrigin);
				double lc = vec3_length(curDir);
				double lg = vec3_length(goalDir);
				if (lc > 1e-5 && lg > 1e-5)
				{
					VecType curU = vec3_mul(curDir, 1.0 / lc);
					VecType goalU = vec3_mul(goalDir, 1.0 / lg);
					Matrix W_lin = MatLinearOnly(W_cur);

					if (i == 0)
					{
						IkQuat q = QuatFromTo(curU, goalU);
						if (useSingleAxisHinge)
						{
							Matrix dSwing = MatLinearOnly(W_lin * MatrixFromQuat(q) * W_lin.GetInversed());
							Matrix W_bend_swing = relBendValid ? (relBendFromParent * (dSwing * W_cur)) : M_pre1;
							VecType curHingeW = TransformDir3(W_bend_swing, effHingeLocal);
							if (vec3_length(curHingeW) > 1e-5)
							{
								curHingeW = vec3_normalize(curHingeW);
								VecType desiredHingeW = triNormal;
								if (hingeHi > 1e-3 && hingeLo >= -1e-3)
									desiredHingeW = triNormal;
								else if (hingeLo < -1e-3 && hingeHi <= 1e-3)
									desiredHingeW = vec3_mul(triNormal, -1.0);
								else if (vec3_dot(curHingeW, triNormal) < 0.0)
									desiredHingeW = vec3_mul(triNormal, -1.0);

								VecType hCurP = vec3_sub(curHingeW, vec3_mul(goalU, vec3_dot(curHingeW, goalU)));
								VecType hDesP = vec3_sub(desiredHingeW, vec3_mul(goalU, vec3_dot(desiredHingeW, goalU)));
								if (vec3_length(hCurP) > 1e-5 && vec3_length(hDesP) > 1e-5)
								{
									hCurP = vec3_normalize(hCurP);
									hDesP = vec3_normalize(hDesP);
									double twistAng = std::atan2(
										vec3_dot(vec3_cross(hCurP, hDesP), goalU),
										std::clamp(vec3_dot(hCurP, hDesP), -1.0, 1.0)
									);
									q = QuatMul(QuatFromAxisAngle(goalU, twistAng), q);
								}
							}
						}
						if (blend < 0.9999)
							q = QuatSlerp(IkQuat{ 0.0, 0.0, 0.0, 1.0 }, q, blend);
						Matrix R_world = MatrixFromQuat(q);
						Delta = MatLinearOnly(W_lin * R_world * W_lin.GetInversed());
					}
					else if (useSingleAxisHinge)
					{
						VecType hingeW = TransformDir3(W_cur, effHingeLocal);
						if (vec3_length(hingeW) > 1e-5)
						{
							hingeW = vec3_normalize(hingeW);
							VecType cP = vec3_sub(curU, vec3_mul(hingeW, vec3_dot(curU, hingeW)));
							VecType gP = vec3_sub(goalU, vec3_mul(hingeW, vec3_dot(goalU, hingeW)));
							if (vec3_length(cP) > 1e-5 && vec3_length(gP) > 1e-5)
							{
								cP = vec3_normalize(cP);
								gP = vec3_normalize(gP);
								double angDeg = std::atan2(
									vec3_dot(vec3_cross(cP, gP), hingeW),
									std::clamp(vec3_dot(cP, gP), -1.0, 1.0)
								) * (180.0 / 3.14159265358979323846);
								angDeg = std::clamp(angDeg, hingeLo, hingeHi) * blend;
								double rx = (singleAxis == 0) ? angDeg : 0.0;
								double ry = (singleAxis == 1) ? angDeg : 0.0;
								double rz = (singleAxis == 2) ? angDeg : 0.0;
								Delta = matrix_build(0.0, 0.0, 0.0, rx, ry, rz, 1.0, 1.0, 1.0).matrix;
							}
						}
					}
					else
					{
						IkQuat q = QuatFromTo(curU, goalU);
						if (blend < 0.9999)
							q = QuatSlerp(IkQuat{ 0.0, 0.0, 0.0, 1.0 }, q, blend);
						Matrix R_world = MatrixFromQuat(q);
						Delta = MatLinearOnly(W_lin * R_world * W_lin.GetInversed());

						// Enforce custom bend axis & angle constraints on the bend bone (i == 1)
						bool hasCustomConstraint = (enabledAxisCount < 3 || maxAllowedBendDeg < 179.9);
						for (int a = 0; a < 3; a++)
						{
							if (std::abs((double)bendMin.Real(a) - (-180.0)) > 0.1 || std::abs((double)bendMax.Real(a) - 180.0) > 0.1)
								hasCustomConstraint = true;
						}
						if (hasCustomConstraint)
						{
							VecType eul = ExtRigMatrixToMineImatorEuler(Delta);
							double c[3] = { eul.x, eul.y, eul.z };
							for (int a = 0; a < 3; a++)
							{
								if (!bendAxis.Real(a))
								{
									c[a] = 0.0;
								}
								else
								{
									double lo = bendMin.Real(a);
									double hi = bendMax.Real(a);
									if (bendInvert.Real(a))
									{
										double tLo = -hi;
										double tHi = -lo;
										lo = tLo;
										hi = tHi;
									}
									c[a] = std::clamp(c[a], lo, hi);
								}
							}
							Delta = matrix_build(0.0, 0.0, 0.0, c[0], c[1], c[2], 1.0, 1.0, 1.0).matrix;
						}
					}
				}
			}

			if (i == 0)
				solvedParentWorld = Delta * W_cur;

			auto oldIt = g_extRigIkDeltas.constFind(bones[i]);
			if (oldIt == g_extRigIkDeltas.constEnd() || MatsDiffer(oldIt.value(), Delta))
			{
				g_extRigIkDeltas[bones[i]] = Delta;
				anyChanged = true;
			}
		}

		if (anyChanged)
		{
			parentObj->update_matrix = true;
			bendObj->update_matrix = true;
		}
		return true;
	}

	BoolType ext_rig_solve_custom_bend_ik(ScopeAny self, IntType parentTl, IntType bendTl)
	{
		return SolveCustomBendIkImpl(self, parentTl, bendTl, parentTl);
	}

	void ext_rig_solve_bone_ik(ScopeAny self, IntType effectorTl)
	{
		(void)self;
		extern IntType tl_ext_get_custom_bend_bone(IntType parentTl);
		extern IntType tl_ext_get_custom_bend_parent(IntType boneTl);
		IntType customBendTl = tl_ext_get_custom_bend_bone(effectorTl);
		if (customBendTl != null_)
		{
			ext_rig_solve_custom_bend_ik(self, effectorTl, customBendTl);
			return;
		}
		if (!ext_rig_is_bone_tl(effectorTl))
			return;

		obj_timeline* effObj = ObjType(obj_timeline, effectorTl);
		if (!effObj)
			return;

		VarType targetVar = effObj->value.Value(e_value_IK_TARGET);
		RealType blend = std::clamp((double)effObj->value.Value(e_value_IK_BLEND).ToReal(), 0.0, 1.0);
		if (targetVar != null_ && instance_exists(targetVar) && blend > 1e-4)
		{
			// If this bone is designated as a parent's Custom Bend Bone and the parent has no IK target,
			// solve the 2-bone constrained custom bend IK driven by this bone's IK target.
			IntType bendParentTl = tl_ext_get_custom_bend_parent(effectorTl);
			if (bendParentTl != null_ && instance_exists(bendParentTl))
			{
				obj_timeline* bpObj = ObjType(obj_timeline, bendParentTl);
				if (bpObj && (bpObj->value.Value(e_value_IK_TARGET) == null_ || !instance_exists(bpObj->value.Value(e_value_IK_TARGET))))
				{
					SolveCustomBendIkImpl(self, bendParentTl, effectorTl, effectorTl);
					return;
				}
			}
		}
		if (targetVar == null_ || !instance_exists(targetVar) || blend <= 1e-4)
		{
			if (g_extRigIkChainBones.contains(effectorTl))
			{
				const QVector<IntType> prevBones = g_extRigIkChainBones.take(effectorTl);
				for (IntType bt : prevBones)
				{
					if (!IsBoneOwnedByOtherIkChain(bt, effectorTl) && g_extRigIkDeltas.remove(bt) > 0 && bt > 0 && instance_exists(bt))
						ObjType(obj_timeline, bt)->update_matrix = true;
				}
			}
			else if (!IsBoneOwnedByOtherIkChain(effectorTl, effectorTl) && g_extRigIkDeltas.remove(effectorTl) > 0)
			{
				effObj->update_matrix = true;
			}
			return;
		}

		extern IntType tl_ext_get_ik_chain_length(IntType tlId);
		const int maxChainLen = std::clamp((int)tl_ext_get_ik_chain_length(effectorTl), 1, 8);
		const IntType rootTlId = ext_rig_get_root_tl(effectorTl);
		auto rig = ext_rig_get_model_for_tl(effectorTl);
		if (rootTlId == null_ || !rig)
			return;

		// Walk up parents to build top-to-bottom bone chain [bones[0] ... bones[K-1] = effectorTl]
		QVector<IntType> bonesRev;
		bonesRev.reserve(maxChainLen);
		IntType curTl = effectorTl;
		for (int step = 0; step < maxChainLen && curTl > 0 && instance_exists(curTl); step++)
		{
			if (!ext_rig_is_bone_tl(curTl))
				break;
			obj_timeline* curObj = ObjType(obj_timeline, curTl);
			if (!curObj || (IntType)curObj->part_of != rootTlId)
				break;
			bonesRev.append(curTl);
			VarType pVar = curObj->parent;
			if (pVar == null_ || !instance_exists(pVar))
				break;
			IntType pTl = (IntType)pVar;
			if (!ext_rig_is_bone_tl(pTl) || (IntType)ObjType(obj_timeline, pTl)->part_of != rootTlId)
				break;
			curTl = pTl;
		}

		const int K = bonesRev.size();
		if (K <= 0)
			return;

		QVector<IntType> bones(K);
		for (int i = 0; i < K; i++)
			bones[i] = bonesRev[K - 1 - i];

		// Clear deltas on any previously controlled ancestor bones no longer in the chain
		if (g_extRigIkChainBones.contains(effectorTl))
		{
			const QVector<IntType> oldBones = g_extRigIkChainBones.value(effectorTl);
			for (IntType obt : oldBones)
			{
				if (!bones.contains(obt) && !IsBoneOwnedByOtherIkChain(obt, effectorTl) && g_extRigIkDeltas.remove(obt) > 0 && obt > 0 && instance_exists(obt))
					ObjType(obj_timeline, obt)->update_matrix = true;
			}
		}
		g_extRigIkChainBones[effectorTl] = bones;

		// Reconstruct idempotent pre-IK world transforms and child relative transforms
		QVector<Matrix> M_pre(K);
		QVector<Matrix> relMats(K, Matrix::Identity());
		QVector<bool> relValid(K, false);
		M_pre[0] = ObjType(obj_timeline, bones[0])->matrix_parent_pre_ik.matrix;
		for (int i = 1; i < K; i++)
		{
			Matrix curParent = ObjType(obj_timeline, bones[i - 1])->matrix_render.matrix;
			Matrix curPre = ObjType(obj_timeline, bones[i])->matrix_parent_pre_ik.matrix;
			if (std::abs(MatDet3x3(curParent)) > 1e-8)
			{
				relMats[i] = curPre * curParent.GetInversed();
				relValid[i] = true;
				M_pre[i] = relMats[i] * M_pre[i - 1];
			}
			else
			{
				M_pre[i] = curPre;
			}
		}

		// Determine effector local tip vector from ExternalRigModel
		VecType effLocalTip(0.0, 0.0, 4.0);
		{
			const QString effName = effObj->model_part_name.Str().QStr();
			auto bIt = rig->boneNameToIndex.constFind(effName);
			if (bIt != rig->boneNameToIndex.constEnd())
				effLocalTip = rig->bones[bIt.value()].localTip;
		}
		if (vec3_length(effLocalTip) < 1e-4)
			effLocalTip = VecType(0.0, 0.0, 4.0);

		QVector<VecType> J(K + 1);
		for (int i = 0; i < K; i++)
			J[i] = VecType(M_pre[i].m[12], M_pre[i].m[13], M_pre[i].m[14]);
		J[K] = TransformPoint3(M_pre[K - 1], effLocalTip);

		QVector<VecType> localNext(K);
		QVector<double> segLen(K, 0.0);
		for (int i = 0; i < K; i++)
		{
			if (i < K - 1)
			{
				localNext[i] = (std::abs(MatDet3x3(M_pre[i])) > 1e-8)
					? TransformPoint3(M_pre[i].GetInversed(), J[i + 1])
					: VecType(0.0, 0.0, 0.0);
			}
			else
			{
				localNext[i] = effLocalTip;
			}
			segLen[i] = vec3_length(vec3_sub(J[i + 1], J[i]));
		}

		// Target, Pole Target, and Twist Angle Offset
		obj_timeline* targetObj = ObjType(obj_timeline, (IntType)targetVar);
		VecType targetPos = J[K];
		if (targetObj)
		{
			if (targetObj->world_pos.IsArray())
				targetPos = VecType(targetObj->world_pos.Value(X_), targetObj->world_pos.Value(Y_), targetObj->world_pos.Value(Z_));
			else
				targetPos = VecType(targetObj->matrix_render.matrix.m[12], targetObj->matrix_render.matrix.m[13], targetObj->matrix_render.matrix.m[14]);
		}

		VarType poleVar = effObj->value.Value(e_value_IK_TARGET_ANGLE);
		bool hasPole = (poleVar != null_ && instance_exists(poleVar));
		VecType polePos(0.0, 0.0, 0.0);
		if (hasPole)
		{
			obj_timeline* poleObj = ObjType(obj_timeline, (IntType)poleVar);
			if (poleObj)
			{
				if (poleObj->world_pos.IsArray())
					polePos = VecType(poleObj->world_pos.Value(X_), poleObj->world_pos.Value(Y_), poleObj->world_pos.Value(Z_));
				else
					polePos = VecType(poleObj->matrix_render.matrix.m[12], poleObj->matrix_render.matrix.m[13], poleObj->matrix_render.matrix.m[14]);
			}
			else
				hasPole = false;
		}
		double angleOffsetDeg = (double)effObj->value.Value(e_value_IK_ANGLE_OFFSET).ToReal();
		double angleOffsetRad = angleOffsetDeg * kDegToRad;

		// Solve joint target positions P[0..K]
		QVector<VecType> P = J;
		if (K == 1)
		{
			VecType diff = vec3_sub(targetPos, J[0]);
			double d = vec3_length(diff);
			VecType dir = (d > 1e-4) ? vec3_mul(diff, 1.0 / d) : vec3_normalize(vec3_sub(J[1], J[0]));
			P[0] = J[0];
			P[1] = vec3_add(J[0], vec3_mul(dir, segLen[0]));
		}
		else if (K == 2 && segLen[0] > 1e-4 && segLen[1] > 1e-4)
		{
			double L1 = segLen[0];
			double L2 = segLen[1];
			VecType A = J[0];
			VecType toT = vec3_sub(targetPos, A);
			double dist = vec3_length(toT);
			VecType axisDir = (dist > 1e-4)
				? vec3_mul(toT, 1.0 / dist)
				: (vec3_length(vec3_sub(J[2], A)) > 1e-4 ? vec3_normalize(vec3_sub(J[2], A)) : VecType(0.0, 0.0, -1.0));

			double minReach = std::abs(L1 - L2) + 1e-4;
			double maxReach = std::max(minReach + 1e-4, L1 + L2 - 1e-4);
			double d = std::clamp(dist, minReach, maxReach);

			double cosA = std::clamp((L1 * L1 + d * d - L2 * L2) / (2.0 * L1 * d), -1.0, 1.0);
			double sinA = std::sqrt(std::max(0.0, 1.0 - cosA * cosA));

			VecType bendDir = ChooseDefaultBendDir(M_pre[0], A, J[1], J[2], axisDir, hasPole, polePos);
			if (std::abs(angleOffsetRad) > 1e-5)
				bendDir = vec3_normalize(RotateVecRodrigues(bendDir, axisDir, angleOffsetRad));

			P[0] = A;
			P[1] = vec3_add(A, vec3_add(vec3_mul(axisDir, L1 * cosA), vec3_mul(bendDir, L1 * sinA)));
			P[2] = vec3_add(A, vec3_mul(axisDir, d));
		}
		else
		{
			// N-bone FABRIK (supports K >= 2 including zero-length helpers)
			double totalLen = 0.0;
			for (int i = 0; i < K; i++)
				totalLen += segLen[i];

			VecType toT = vec3_sub(targetPos, J[0]);
			double dist = vec3_length(toT);
			VecType axisDir = (dist > 1e-4) ? vec3_mul(toT, 1.0 / dist) : VecType(0.0, 0.0, -1.0);

			if (dist >= totalLen - 1e-4 && totalLen > 1e-4)
			{
				P[0] = J[0];
				for (int i = 0; i < K; i++)
					P[i + 1] = vec3_add(P[i], vec3_mul(axisDir, segLen[i]));
			}
			else
			{
				if (hasPole && K >= 2)
				{
					int mid = K / 2;
					VecType pull = vec3_sub(polePos, P[mid]);
					double pl = vec3_length(pull);
					if (pl > 1e-4)
						P[mid] = vec3_add(P[mid], vec3_mul(pull, std::min(0.25 * totalLen / pl, 1.0)));
				}
				for (int it = 0; it < 12; it++)
				{
					// Forward pass from target
					P[K] = targetPos;
					for (int i = K - 1; i >= 0; i--)
					{
						if (segLen[i] < 1e-4) { P[i] = P[i + 1]; continue; }
						VecType dv = vec3_sub(P[i], P[i + 1]);
						double l = vec3_length(dv);
						VecType u = (l > 1e-6) ? vec3_mul(dv, 1.0 / l) : vec3_mul(axisDir, -1.0);
						P[i] = vec3_add(P[i + 1], vec3_mul(u, segLen[i]));
					}
					// Backward pass anchored at root J[0]
					P[0] = J[0];
					for (int i = 0; i < K; i++)
					{
						if (segLen[i] < 1e-4) { P[i + 1] = P[i]; continue; }
						VecType dv = vec3_sub(P[i + 1], P[i]);
						double l = vec3_length(dv);
						VecType u = (l > 1e-6) ? vec3_mul(dv, 1.0 / l) : axisDir;
						P[i + 1] = vec3_add(P[i], vec3_mul(u, segLen[i]));
					}
					if (vec3_length(vec3_sub(P[K], targetPos)) < 1e-3)
						break;
				}
				if (hasPole && K >= 2)
				{
					// Orient chain plane toward pole around axisDir
					VecType curMid = vec3_sub(P[K / 2], P[0]);
					VecType curPerp = vec3_sub(curMid, vec3_mul(axisDir, vec3_dot(curMid, axisDir)));
					VecType poleOff = vec3_sub(polePos, P[0]);
					VecType polePerp = vec3_sub(poleOff, vec3_mul(axisDir, vec3_dot(poleOff, axisDir)));
					if (vec3_length(curPerp) > 1e-4 && vec3_length(polePerp) > 1e-4)
					{
						IkQuat qPole = QuatFromTo(vec3_normalize(curPerp), vec3_normalize(polePerp));
						Matrix rPole = MatrixFromQuat(qPole);
						for (int i = 1; i <= K; i++)
							P[i] = vec3_add(P[0], rPole * vec3_sub(P[i], P[0]));
					}
				}
			}

			if (std::abs(angleOffsetRad) > 1e-5)
			{
				for (int i = 1; i <= K; i++)
					P[i] = vec3_add(P[0], RotateVecRodrigues(vec3_sub(P[i], P[0]), axisDir, angleOffsetRad));
			}
		}

		// Convert solved world segment directions into per-bone local pre-multiply delta matrices
		BoolType anyChanged = false;
		Matrix solvedWorld = M_pre[0];
		for (int i = 0; i < K; i++)
		{
			Matrix W_cur = (i == 0) ? M_pre[0] : (relValid[i] ? (relMats[i] * solvedWorld) : M_pre[i]);
			Matrix Delta = Matrix::Identity();

			if (segLen[i] > 1e-4 && std::abs(MatDet3x3(W_cur)) > 1e-8)
			{
				VecType curOrigin(W_cur.m[12], W_cur.m[13], W_cur.m[14]);
				VecType curDir = TransformDir3(W_cur, localNext[i]);
				VecType goalDir = vec3_sub(P[i + 1], curOrigin);
				double lc = vec3_length(curDir);
				double lg = vec3_length(goalDir);
				if (lc > 1e-5 && lg > 1e-5)
				{
					VecType curU = vec3_mul(curDir, 1.0 / lc);
					VecType goalU = vec3_mul(goalDir, 1.0 / lg);
					IkQuat q = QuatFromTo(curU, goalU);
					if (K == 1 && std::abs(angleOffsetRad) > 1e-5)
						q = QuatMul(QuatFromAxisAngle(goalU, angleOffsetRad), q);
					if (blend < 0.9999)
						q = QuatSlerp(IkQuat{ 0.0, 0.0, 0.0, 1.0 }, q, blend);
					Matrix R_world = MatrixFromQuat(q);
					Matrix W_lin = MatLinearOnly(W_cur);
					Delta = MatLinearOnly(W_lin * R_world * W_lin.GetInversed());
				}
			}

			solvedWorld = Delta * W_cur;
			auto oldIt = g_extRigIkDeltas.constFind(bones[i]);
			if (oldIt == g_extRigIkDeltas.constEnd() || MatsDiffer(oldIt.value(), Delta))
			{
				g_extRigIkDeltas[bones[i]] = Delta;
				anyChanged = true;
			}
		}

		if (anyChanged)
		{
			for (int i = 0; i < K; i++)
				ObjType(obj_timeline, bones[i])->update_matrix = true;
		}
	}

	// =========================================================================
	// Timeline Part Spawning & Project Load Sync
	// =========================================================================
	static IntType CreateBoneTimeline(ScopeAny self, IntType rootTlId, const ExtRigBone& bone, IntType parentTlId)
	{
		obj_timeline* rootObj = ObjType(obj_timeline, rootTlId);
		withOne (obj_timeline, (new obj_timeline)->id, self->id)
		{
			self->type = e_tl_type_BODYPART;
			self->temp = rootObj->temp;
			self->model_part = null_;
			self->model_part_name = StringType(bone.name);
			self->part_of = rootTlId;
			self->inherit_alpha = true;
			self->inherit_color = true;
			self->inherit_texture = true;
			self->inherit_surface = true;
			self->inherit_subsurface = true;
			self->inherit_rot_point = true;
			self->scale_resize = false;
			self->backfaces = false;
			self->shadows = true;
			self->part_parent_save_id = /*""*/ STR(0);
			self->show_tool_position = true;
			self->tree_extend = false;
			self->depth = IntType(0);
			tl_set_parent(ScopeAny(self), { parentTlId });
			tl_update_depth(ScopeAny(self));
			tl_value_spawn(ScopeAny(self));
			// Reset bone's own rotation point to (0,0,0) so its origin matches the bone joint!
			self->rot_point = point3D(IntType(0), IntType(0), IntType(0));
			tl_update_rot_point(ScopeAny(self));
			tl_update_value_types(ScopeAny(self));
			tl_update_type_name(ScopeAny(self));
			tl_update_display_name(ScopeAny(self));
			self->update_matrix = true;
			return self->id;
		}
		return null_;
	}

	void ext_rig_spawn_timeline_parts(ScopeAny self, IntType rootTlId, BoolType collapseRoot)
	{
		if (rootTlId == null_ || !instance_exists(rootTlId))
			return;
		obj_timeline* rootObj = ObjType(obj_timeline, rootTlId);
		auto rig = ext_rig_get_model_for_temp(rootObj->temp);
		if (!rig || rig->bones.isEmpty())
			return;

		if (rootObj->part_list == null_)
			rootObj->part_list = ds_list_create();

		QVector<IntType> spawnedTls(rig->bones.size(), null_);
		for (int i = 0; i < rig->bones.size(); i++)
		{
			const ExtRigBone& bone = rig->bones[i];
			IntType parentTl = rootTlId;
			if (bone.parentIndex >= 0 && bone.parentIndex < i && spawnedTls[bone.parentIndex] != null_)
				parentTl = spawnedTls[bone.parentIndex];

			IntType btl = CreateBoneTimeline(self, rootTlId, bone, parentTl);
			if (btl != null_)
			{
				spawnedTls[i] = btl;
				ds_list_add({ rootObj->part_list, btl });
			}
		}

		if (collapseRoot)
			rootObj->tree_extend = false;
		if (global::_app)
			global::_app->project_ik_part_array = null_;
	}

	void ext_rig_sync_timeline_parts(ScopeAny self, IntType rootTlId)
	{
		if (rootTlId == null_ || !instance_exists(rootTlId))
			return;
		obj_timeline* rootObj = ObjType(obj_timeline, rootTlId);
		auto rig = ext_rig_get_model_for_temp(rootObj->temp);
		if (!rig || rig->bones.isEmpty())
			return;

		if (rootObj->part_list == null_)
			rootObj->part_list = ds_list_create();

		// Build name -> existing timeline lookup
		QHash<QString, IntType> existingByName;
		for (IntType p = 0; p < ds_list_size(rootObj->part_list); p++)
		{
			IntType ptl = (IntType)DsList(rootObj->part_list).Value(p);
			if (ptl > 0 && instance_exists(ptl))
				existingByName[ObjType(obj_timeline, ptl)->model_part_name.Str().QStr()] = ptl;
		}
		// Also catch any loaded children pointing part_of == rootTlId not yet in part_list
		withAll (obj_timeline, noone)
		{
			if (self->part_of == rootTlId && self->type == e_tl_type_BODYPART)
			{
				QString bname = self->model_part_name.Str().QStr();
				if (!existingByName.contains(bname))
					existingByName[bname] = self->id;
			}
		}

		QVector<IntType> orderedTls(rig->bones.size(), null_);
		for (int i = 0; i < rig->bones.size(); i++)
		{
			const ExtRigBone& bone = rig->bones[i];
			IntType parentTl = rootTlId;
			if (bone.parentIndex >= 0 && bone.parentIndex < i && orderedTls[bone.parentIndex] != null_)
				parentTl = orderedTls[bone.parentIndex];

			IntType btl = existingByName.value(bone.name, null_);
			if (btl != null_ && instance_exists(btl))
			{
				obj_timeline* bObj = ObjType(obj_timeline, btl);
				bObj->model_part = null_;
				bObj->show_tool_position = true;
				bObj->inherit_rot_point = true;
				// Re-parent only if parent wasn't explicitly customized to something outside this rig
				if (bObj->parent == null_ || bObj->parent == rootTlId || ((global::_app == nullptr || bObj->parent != global::_app->id) && instance_exists(bObj->parent) && ObjType(obj_timeline, (IntType)bObj->parent)->part_of == rootTlId))
				{
					if ((IntType)bObj->parent != parentTl)
					{
						withOne (obj_timeline, btl, self->id)
							tl_set_parent(ScopeAny(self), { parentTl });
					}
				}
				withOne (obj_timeline, btl, self->id)
				{
					tl_update_value_types(ScopeAny(self));
					tl_update_type_name(ScopeAny(self));
					tl_update_display_name(ScopeAny(self));
					self->update_matrix = true;
				}
			}
			else
			{
				btl = CreateBoneTimeline(self, rootTlId, bone, parentTl);
			}
			orderedTls[i] = btl;
		}

		ds_list_clear(rootObj->part_list);
		for (IntType btl : orderedTls)
		{
			if (btl != null_)
				ds_list_add({ rootObj->part_list, btl });
		}
		rootObj->update_matrix = true;
		if (global::_app)
			global::_app->project_ik_part_array = null_;
	}

	// =========================================================================
	// Fast Pose Hashing & Dynamic CPU Skinning / Morph Target Evaluation
	// =========================================================================
	static void CollectBoneTimelineIds(IntType rootTlId, const ExternalRigModel& rig, QVector<IntType>& outBoneTls)
	{
		outBoneTls.fill(null_, rig.bones.size());
		obj_timeline* rootObj = ObjType(obj_timeline, rootTlId);
		if (!rootObj || rootObj->part_list == null_ || !ds_list_valid(rootObj->part_list))
			return;
		for (IntType p = 0; p < ds_list_size(rootObj->part_list); p++)
		{
			IntType ptl = (IntType)DsList(rootObj->part_list).Value(p);
			if (ptl <= 0 || !instance_exists(ptl))
				continue;
			auto it = rig.boneNameToIndex.constFind(ObjType(obj_timeline, ptl)->model_part_name.Str().QStr());
			if (it != rig.boneNameToIndex.constEnd())
				outBoneTls[it.value()] = ptl;
		}
	}

	static inline uint64_t Fnv1aMix(uint64_t h, const void* data, size_t bytes)
	{
		const uint8_t* p = static_cast<const uint8_t*>(data);
		for (size_t i = 0; i < bytes; i++)
		{
			h ^= p[i];
			h *= 1099511628211ULL;
		}
		return h;
	}

	static IntType AllocateDynamicVbufForSubmesh(const ExtRigSkinnedSubmesh& sm, QVector<uint32_t>& outMeshStarts)
	{
		outMeshStarts.clear();
		if (sm.restVerts.isEmpty() || sm.indices.size() < 3)
			return null_;

		VertexBuffer* vbuf = new VertexBuffer();
		// Split cleanly into MAX_MESH_INDICES chunks if huge, keeping shared indices inside chunks where practical
		const int totalTris = sm.indices.size() / 3;
		if (sm.indices.size() <= MAX_MESH_INDICES)
		{
			Mesh<>* mesh = new Mesh<>;
			mesh->numVertices = sm.restVerts.size();
			mesh->numIndices = sm.indices.size();
			mesh->vertexData.Alloc(mesh->numVertices);
			mesh->indexData.Alloc(mesh->numIndices);
			for (int v = 0; v < sm.restVerts.size(); v++)
			{
				const ExtRigSkinnedVert& sv = sm.restVerts[v];
				Vertex& dst = mesh->vertexData[v];
				dst = Vertex();
				dst.x = sv.px; dst.y = sv.py; dst.z = sv.pz;
				dst.SetNormal(sv.nx, sv.ny, sv.nz);
				dst.SetTangent(sv.tx, sv.ty, sv.tz);
				dst.u = sv.u; dst.v = sv.v;
				IntType col = make_color_rgb(
					std::clamp((int)std::round(sv.r * 255.0f), 0, 255),
					std::clamp((int)std::round(sv.g * 255.0f), 0, 255),
					std::clamp((int)std::round(sv.b * 255.0f), 0, 255));
				dst.SetColor(col, std::clamp((double)sv.a, 0.0, 1.0));
			}
			for (int i = 0; i < mesh->numIndices; i++)
				mesh->indexData[i] = sm.indices[i];
			mesh->bounds = Bounds(mesh->vertexData);
			mesh->CreateBuffers(false); // Keep CPU vertexData alive for fast in-place UpdateVertexBuffer()!
			vbuf->meshes.append(mesh);
			vbuf->numIndices = mesh->numIndices;
			outMeshStarts.append(0);
		}
		else
		{
			// Huge mesh fallback: expand per-chunk unindexed vertices in batches <= MAX_MESH_INDICES
			int triCursor = 0;
			while (triCursor < totalTris)
			{
				int batchTris = std::min(totalTris - triCursor, MAX_MESH_INDICES / 3);
				int nVerts = batchTris * 3;
				Mesh<>* mesh = new Mesh<>;
				mesh->numVertices = nVerts;
				mesh->numIndices = nVerts;
				mesh->vertexData.Alloc(nVerts);
				mesh->indexData.Alloc(nVerts);
				for (int i = 0; i < nVerts; i++)
				{
					uint32_t srcIdx = sm.indices[(uint32_t)triCursor * 3u + (uint32_t)i];
					const ExtRigSkinnedVert& sv = sm.restVerts[(int)srcIdx];
					Vertex& dst = mesh->vertexData[i];
					dst = Vertex();
					dst.x = sv.px; dst.y = sv.py; dst.z = sv.pz;
					dst.SetNormal(sv.nx, sv.ny, sv.nz);
					dst.SetTangent(sv.tx, sv.ty, sv.tz);
					dst.u = sv.u; dst.v = sv.v;
					IntType col = make_color_rgb(
						std::clamp((int)std::round(sv.r * 255.0f), 0, 255),
						std::clamp((int)std::round(sv.g * 255.0f), 0, 255),
						std::clamp((int)std::round(sv.b * 255.0f), 0, 255));
					dst.SetColor(col, std::clamp((double)sv.a, 0.0, 1.0));
					mesh->indexData[i] = (uint32_t)i;
				}
				mesh->bounds = Bounds(mesh->vertexData);
				mesh->CreateBuffers(false);
				vbuf->meshes.append(mesh);
				vbuf->numIndices += nVerts;
				outMeshStarts.append((uint32_t)triCursor * 3u);
				triCursor += batchTris;
			}
		}
		return vbuf->id;
	}

	BoolType ext_rig_render_root_tl(IntType rootTlId, IntType modelMapId, VarType res)
	{
		auto rig = ext_rig_get_model_by_map(modelMapId);
		if (!rig)
			return false;

		// Rigid-only rig (e.g. multi-group OBJ, Blockbench outliner, rigid glTF): child bone timelines
		// render their own rigidVbufMap submeshes via ext_rig_render_bone_tl.
		if (rig->skinnedSubmeshes.isEmpty())
			return true;

		ExternalRigInstance& inst = g_extRigInstances[rootTlId];
		if (!inst.hasBuiltOnce || inst.modelMapId != modelMapId || inst.dynamicVbufIds.size() != rig->skinnedSubmeshes.size())
		{
			FreeInstanceBuffers(inst);
			inst.rootTlId = rootTlId;
			inst.modelMapId = modelMapId;
			inst.dynamicVbufIds.resize(rig->skinnedSubmeshes.size());
			inst.submeshMeshStarts.resize(rig->skinnedSubmeshes.size());
			for (int s = 0; s < rig->skinnedSubmeshes.size(); s++)
				inst.dynamicVbufIds[s] = AllocateDynamicVbufForSubmesh(rig->skinnedSubmeshes[s], inst.submeshMeshStarts[s]);
			inst.hasBuiltOnce = true;
			inst.lastPoseHash = 0;
		}

		// Compute current bone transforms in root model render space + morph weights
		obj_timeline* rootObj = ObjType(obj_timeline, rootTlId);
		Matrix rootInv = rootObj->matrix_render.matrix.GetInversed();

		QVector<IntType> boneTls;
		CollectBoneTimelineIds(rootTlId, *rig, boneTls);

		QVector<Matrix> boneInRoot(rig->bones.size());
		for (int b = 0; b < rig->bones.size(); b++)
		{
			IntType btl = boneTls[b];
			if (btl > 0 && instance_exists(btl))
				boneInRoot[b] = ObjType(obj_timeline, btl)->matrix_render.matrix * rootInv;
			else
				boneInRoot[b] = rig->bones[b].restWorld;
		}

		QVector<RealType> morphWeights;
		ext_rig_get_morph_weights_for_tl(rootTlId, morphWeights);

		// Compute dirty hash to skip redundant CPU skinning across shadow/depth/diffuse passes within the same frame!
		uint64_t poseHash = 14695981039346656037ULL;
		for (int b = 0; b < boneInRoot.size(); b++)
		{
			double vals[16];
			for (int k = 0; k < 16; k++) vals[k] = (double)boneInRoot[b].m[k];
			poseHash = Fnv1aMix(poseHash, vals, sizeof(vals));
		}
		for (int m = 0; m < morphWeights.size(); m++)
		{
			double w = (double)morphWeights[m];
			poseHash = Fnv1aMix(poseHash, &w, sizeof(w));
		}
		if (poseHash == 0)
			poseHash = 1;

		if (poseHash != inst.lastPoseHash)
		{
			inst.lastPoseHash = poseHash;

			QVector<int> activeMorphs;
			for (int m = 0; m < std::min(morphWeights.size(), rig->morphTargets.size()); m++)
			{
				if (std::abs((double)morphWeights[m]) > 1e-5)
					activeMorphs.append(m);
			}

			for (int s = 0; s < rig->skinnedSubmeshes.size(); s++)
			{
				IntType vbufId = inst.dynamicVbufIds[s];
				if (vbufId <= 0)
					continue;
				VertexBuffer* vbuf = FindVertexBuffer(vbufId);
				if (!vbuf || vbuf->meshes.isEmpty())
					continue;

				const ExtRigSkinnedSubmesh& sm = rig->skinnedSubmeshes[s];
				const int nVerts = sm.restVerts.size();

				// Stage 1: Rest vertices + morph targets
				QVector<float> posX(nVerts), posY(nVerts), posZ(nVerts);
				QVector<float> normX(nVerts), normY(nVerts), normZ(nVerts);
				QVector<float> tanX(nVerts), tanY(nVerts), tanZ(nVerts);
				for (int v = 0; v < nVerts; v++)
				{
					const ExtRigSkinnedVert& sv = sm.restVerts[v];
					posX[v] = sv.px; posY[v] = sv.py; posZ[v] = sv.pz;
					normX[v] = sv.nx; normY[v] = sv.ny; normZ[v] = sv.nz;
					tanX[v] = sv.tx; tanY[v] = sv.ty; tanZ[v] = sv.tz;
				}
				for (int mIdx : activeMorphs)
				{
					const float w = (float)morphWeights[mIdx];
					const ExtRigMorphTarget& mt = rig->morphTargets[mIdx];
					if (s < mt.submeshDeltas.size())
					{
						for (const ExtRigMorphDelta& d : mt.submeshDeltas[s])
						{
							if (d.vertIdx < (uint32_t)nVerts)
							{
								posX[d.vertIdx] += d.dx * w;
								posY[d.vertIdx] += d.dy * w;
								posZ[d.vertIdx] += d.dz * w;
								normX[d.vertIdx] += d.dnx * w;
								normY[d.vertIdx] += d.dny * w;
								normZ[d.vertIdx] += d.dnz * w;
							}
						}
					}
				}

				// Stage 2: Precompute final per-bone / per-joint skin matrices and cofactor normal 3x3 matrices
				const bool hasSkin = (sm.skinIndex >= 0 && sm.skinIndex < rig->skins.size());
				QVector<std::array<float, 12>> skinMats; // 3 rows x 4 cols (row-dot) for cache-friendly inner loop
				QVector<std::array<float, 9>> normMats;
				if (hasSkin)
				{
					const ExtRigSkin& skin = rig->skins[sm.skinIndex];
					skinMats.resize(skin.jointBoneIndices.size());
					normMats.resize(skin.jointBoneIndices.size());
					for (int j = 0; j < skin.jointBoneIndices.size(); j++)
					{
						IntType bIdx = skin.jointBoneIndices[j];
						Matrix invBind = (j < skin.inverseBindMatrices.size()) ? skin.inverseBindMatrices[j] : Matrix::Identity();
						Matrix bw = (bIdx >= 0 && bIdx < boneInRoot.size()) ? boneInRoot[bIdx] : Matrix::Identity();
						// matrix_multiply(invBind, bw) = invBind * bw applies invBind FIRST, then bone world
						Matrix smat = invBind * bw;
						skinMats[j] = {
							(float)smat.m[0], (float)smat.m[4], (float)smat.m[8],  (float)smat.m[12],
							(float)smat.m[1], (float)smat.m[5], (float)smat.m[9],  (float)smat.m[13],
							(float)smat.m[2], (float)smat.m[6], (float)smat.m[10], (float)smat.m[14]
						};
						// Cofactor (signed inverse-transpose upper 3x3) for normal invariance under non-uniform scale
						double a00 = smat.m[0], a01 = smat.m[4], a02 = smat.m[8];
						double a10 = smat.m[1], a11 = smat.m[5], a12 = smat.m[9];
						double a20 = smat.m[2], a21 = smat.m[6], a22 = smat.m[10];
						double c00 = a11 * a22 - a12 * a21, c01 = -(a10 * a22 - a12 * a20), c02 = a10 * a21 - a11 * a20;
						double c10 = -(a01 * a22 - a02 * a21), c11 = a00 * a22 - a02 * a20, c12 = -(a00 * a21 - a01 * a20);
						double c20 = a01 * a12 - a02 * a11, c21 = -(a00 * a12 - a02 * a10), c22 = a00 * a11 - a01 * a10;
						double det = a00 * c00 + a01 * c01 + a02 * c02;
						if (det < 0.0) { c00=-c00; c01=-c01; c02=-c02; c10=-c10; c11=-c11; c12=-c12; c20=-c20; c21=-c21; c22=-c22; }
						normMats[j] = {
							(float)c00, (float)c01, (float)c02,
							(float)c10, (float)c11, (float)c12,
							(float)c20, (float)c21, (float)c22
						};
					}
				}
				else
				{
					// Morph-only mesh attached rigidly to a bone node
					Matrix smat = (sm.rigidOwnerBone >= 0 && sm.rigidOwnerBone < boneInRoot.size())
						? (rig->bones[sm.rigidOwnerBone].origFromUnit * boneInRoot[sm.rigidOwnerBone])
						: Matrix::Identity();
					skinMats.resize(1);
					normMats.resize(1);
					skinMats[0] = {
						(float)smat.m[0], (float)smat.m[4], (float)smat.m[8],  (float)smat.m[12],
						(float)smat.m[1], (float)smat.m[5], (float)smat.m[9],  (float)smat.m[13],
						(float)smat.m[2], (float)smat.m[6], (float)smat.m[10], (float)smat.m[14]
					};
					double a00 = smat.m[0], a01 = smat.m[4], a02 = smat.m[8];
					double a10 = smat.m[1], a11 = smat.m[5], a12 = smat.m[9];
					double a20 = smat.m[2], a21 = smat.m[6], a22 = smat.m[10];
					double c00 = a11 * a22 - a12 * a21, c01 = -(a10 * a22 - a12 * a20), c02 = a10 * a21 - a11 * a20;
					double c10 = -(a01 * a22 - a02 * a21), c11 = a00 * a22 - a02 * a20, c12 = -(a00 * a21 - a01 * a20);
					double c20 = a01 * a12 - a02 * a11, c21 = -(a00 * a12 - a02 * a10), c22 = a00 * a11 - a01 * a10;
					double det = a00 * c00 + a01 * c01 + a02 * c02;
					if (det < 0.0) { c00=-c00; c01=-c01; c02=-c02; c10=-c10; c11=-c11; c12=-c12; c20=-c20; c21=-c21; c22=-c22; }
					normMats[0] = {
						(float)c00, (float)c01, (float)c02,
						(float)c10, (float)c11, (float)c12,
						(float)c20, (float)c21, (float)c22
					};
				}

				const int numMats = skinMats.size();
				auto evalVert = [&](int v, Vertex& dst) {
					const ExtRigSkinnedVert& sv = sm.restVerts[v];
					float lx = posX[v], ly = posY[v], lz = posZ[v];
					float lnx = normX[v], lny = normY[v], lnz = normZ[v];
					float ltx = tanX[v], lty = tanY[v], ltz = tanZ[v];

					float ox = 0, oy = 0, oz = 0;
					float onx = 0, ony = 0, onz = 0;
					float otx = 0, oty = 0, otz = 0;

					if (hasSkin)
					{
						float wSum = 0.0f;
						for (int k = 0; k < 4; k++)
						{
							float w = sv.weights[k];
							uint16_t jIdx = sv.joints[k];
							if (w <= 1e-6f || jIdx >= (uint16_t)numMats)
								continue;
							const auto& M = skinMats[jIdx];
							const auto& N = normMats[jIdx];
							ox  += (M[0] * lx + M[1] * ly + M[2]  * lz + M[3])  * w;
							oy  += (M[4] * lx + M[5] * ly + M[6]  * lz + M[7])  * w;
							oz  += (M[8] * lx + M[9] * ly + M[10] * lz + M[11]) * w;
							onx += (N[0] * lnx + N[1] * lny + N[2] * lnz) * w;
							ony += (N[3] * lnx + N[4] * lny + N[5] * lnz) * w;
							onz += (N[6] * lnx + N[7] * lny + N[8] * lnz) * w;
							otx += (M[0] * ltx + M[1] * lty + M[2]  * ltz) * w;
							oty += (M[4] * ltx + M[5] * lty + M[6]  * ltz) * w;
							otz += (M[8] * ltx + M[9] * lty + M[10] * ltz) * w;
							wSum += w;
						}
						if (wSum <= 1e-5f)
						{
							ox = lx; oy = ly; oz = lz;
							onx = lnx; ony = lny; onz = lnz;
							otx = ltx; oty = lty; otz = ltz;
						}
						else if (std::abs(wSum - 1.0f) > 1e-4f)
						{
							const float invW = 1.0f / wSum;
							ox *= invW; oy *= invW; oz *= invW;
							onx *= invW; ony *= invW; onz *= invW;
							otx *= invW; oty *= invW; otz *= invW;
						}
					}
					else
					{
						const auto& M = skinMats[0];
						const auto& N = normMats[0];
						ox  = M[0] * lx + M[1] * ly + M[2]  * lz + M[3];
						oy  = M[4] * lx + M[5] * ly + M[6]  * lz + M[7];
						oz  = M[8] * lx + M[9] * ly + M[10] * lz + M[11];
						onx = N[0] * lnx + N[1] * lny + N[2] * lnz;
						ony = N[3] * lnx + N[4] * lny + N[5] * lnz;
						onz = N[6] * lnx + N[7] * lny + N[8] * lnz;
						otx = M[0] * ltx + M[1] * lty + M[2]  * ltz;
						oty = M[4] * ltx + M[5] * lty + M[6]  * ltz;
						otz = M[8] * ltx + M[9] * lty + M[10] * ltz;
					}

					float nLen = std::sqrt(onx * onx + ony * ony + onz * onz);
					if (nLen > 1e-6f) { onx /= nLen; ony /= nLen; onz /= nLen; }
					else { onx = 0.0f; ony = 0.0f; onz = 1.0f; }

					// Gram-Schmidt re-orthogonalize tangent against skinned normal for crisp PBR normal maps
					float ndt = onx * otx + ony * oty + onz * otz;
					otx -= onx * ndt;
					oty -= ony * ndt;
					otz -= onz * ndt;
					float tLen = std::sqrt(otx * otx + oty * oty + otz * otz);
					if (tLen > 1e-6f) { otx /= tLen; oty /= tLen; otz /= tLen; }
					else
					{
						if (std::abs(onz) < 0.9f) { otx = -ony; oty = onx; otz = 0.0f; }
						else { otx = 1.0f; oty = 0.0f; otz = 0.0f; }
						float fl = std::sqrt(otx * otx + oty * oty + otz * otz);
						if (fl > 1e-6f) { otx /= fl; oty /= fl; otz /= fl; }
					}

					dst.x = ox; dst.y = oy; dst.z = oz;
					dst.SetNormal(onx, ony, onz);
					dst.SetTangent(otx, oty, otz);
				};

				if (vbuf->meshes.size() == 1 && sm.indices.size() <= MAX_MESH_INDICES)
				{
					Mesh<>* mesh = vbuf->meshes[0];
					#pragma omp parallel for if(nVerts > 512)
					for (int v = 0; v < nVerts; v++)
						evalVert(v, mesh->vertexData[v]);

					mesh->bounds = Bounds(mesh->vertexData);
					mesh->UpdateVertexBuffer();
				}
				else
				{
					for (int mi = 0; mi < vbuf->meshes.size(); mi++)
					{
						Mesh<>* mesh = vbuf->meshes[mi];
						uint32_t startIdx = (mi < inst.submeshMeshStarts[s].size()) ? inst.submeshMeshStarts[s][mi] : 0;
						int count = (int)mesh->numVertices;
						#pragma omp parallel for if(count > 512)
						for (int i = 0; i < count; i++)
							evalVert((int)sm.indices[startIdx + (uint32_t)i], mesh->vertexData[i]);
						mesh->bounds = Bounds(mesh->vertexData);
						mesh->UpdateVertexBuffer();
					}
				}
			}
		}

		// Submit dynamic skinned/morphed submeshes through the unified ExtMesh PBR renderer
		// (Opaque/cutout pass first, then translucent pass)
		for (int pass = 0; pass < 2; pass++)
		{
			for (int s = 0; s < rig->skinnedSubmeshes.size(); s++)
			{
				IntType vbufId = inst.dynamicVbufIds[s];
				if (vbufId <= 0)
					continue;
				ext_mesh_render_vbuf_with_meta(vbufId, modelMapId, rig->skinnedSubmeshes[s].matKey, res, rootTlId, pass);
			}
		}
		return true;
	}

	BoolType ext_rig_render_bone_tl(IntType boneTlId)
	{
		if (!ext_rig_is_bone_tl(boneTlId))
			return false;
		obj_timeline* tlObj = ObjType(obj_timeline, boneTlId);
		IntType rootTlId = (IntType)tlObj->part_of;
		obj_timeline* rootObj = ObjType(obj_timeline, rootTlId);
		if (!rootObj || rootObj->temp == null_ || !instance_exists(rootObj->temp))
			return true;
		VarType mdl = idVar(rootObj->temp, model);
		if (mdl == null_ || !instance_exists(mdl))
			return true;
		IntType modelMapId = idInt(mdl, model_block_map);
		auto rig = ext_rig_get_model_by_map(modelMapId);
		if (!rig)
			return true;

		const QString bname = tlObj->model_part_name.Str().QStr();
		auto bit = rig->boneNameToIndex.constFind(bname);
		if (bit == rig->boneNameToIndex.constEnd())
			return true;
		const ExtRigBone& bone = rig->bones[bit.value()];
		if (bone.rigidVbufMap.isEmpty())
			return true;

		VarType res = rootObj->value_inherit.Value(e_value_TEXTURE_OBJ);
		if (res == null_)
			res = idVar(rootObj->temp, model_tex);
		withOne (Object, rootObj->temp, boneTlId)
			res = temp_get_model_texobj(self, idArr(rootTlId, value_inherit).Value(e_value_TEXTURE_OBJ));
		if ((res == null_ || res == global::mc_res) && idInt(mdl, model_texture_map) != null_)
			res = mdl;

		for (int pass = 0; pass < 2; pass++)
		{
			for (auto vit = bone.rigidVbufMap.constBegin(); vit != bone.rigidVbufMap.constEnd(); ++vit)
			{
				if (vit.value() > 0)
					ext_mesh_render_vbuf_with_meta(vit.value(), modelMapId, vit.key(), res, rootTlId, pass);
			}
		}
		return true;
	}

	// =========================================================================
	// Viewport X-Ray Bone Overlays & 2D Click-Through Picking
	// =========================================================================
	static void DrawBoneWireOctahedron(const VecType& p0, const VecType& p1, RealType lenWorld, RealType scaleMult)
	{
		VecType dir = vec3_sub(p1, p0);
		RealType dLen = vec3_length(dir);
		if (dLen < 0.05)
			return;
		dir = vec3_mul(dir, 1.0 / dLen);
		VecType side = vec3_cross(dir, vec3(0.0, 1.0, 0.0));
		if (vec3_length(side) < 0.05)
			side = vec3_cross(dir, vec3(1.0, 0.0, 0.0));
		side = vec3_normalize(side);
		VecType up = vec3_normalize(vec3_cross(side, dir));

		RealType width = std::clamp(lenWorld * 0.14 * scaleMult, 0.45 * scaleMult, 4.5 * scaleMult);
		VecType collar = vec3_add(p0, vec3_mul(dir, dLen * 0.18));
		VecType c0 = vec3_add(collar, vec3_mul(side, width));
		VecType c1 = vec3_add(collar, vec3_mul(up, width));
		VecType c2 = vec3_sub(collar, vec3_mul(side, width));
		VecType c3 = vec3_sub(collar, vec3_mul(up, width));

		view_shape_line(p0, c0); view_shape_line(p0, c1); view_shape_line(p0, c2); view_shape_line(p0, c3);
		view_shape_line(c0, c1); view_shape_line(c1, c2); view_shape_line(c2, c3); view_shape_line(c3, c0);
		view_shape_line(p1, c0); view_shape_line(p1, c1); view_shape_line(p1, c2); view_shape_line(p1, c3);
	}

	static void DrawBoneJointDiamond(const VecType& c, RealType r)
	{
		VecType px = point3D_add(c, vec3( r, 0, 0)), nx = point3D_add(c, vec3(-r, 0, 0));
		VecType py = point3D_add(c, vec3(0,  r, 0)), ny = point3D_add(c, vec3(0, -r, 0));
		VecType pz = point3D_add(c, vec3(0, 0,  r)), nz = point3D_add(c, vec3(0, 0, -r));
		view_shape_line(px, py); view_shape_line(py, nx); view_shape_line(nx, ny); view_shape_line(ny, px);
		view_shape_line(pz, px); view_shape_line(pz, py); view_shape_line(pz, nx); view_shape_line(pz, ny);
		view_shape_line(nz, px); view_shape_line(nz, py); view_shape_line(nz, nx); view_shape_line(nz, ny);
	}

	static RealType DistPointToSegment2D(RealType px, RealType py, RealType ax, RealType ay, RealType bx, RealType by)
	{
		RealType vx = bx - ax, vy = by - ay;
		RealType wx = px - ax, wy = py - ay;
		RealType c1 = vx * wx + vy * wy;
		if (c1 <= 0.0)
			return std::hypot(px - ax, py - ay);
		RealType c2 = vx * vx + vy * vy;
		if (c2 <= c1)
			return std::hypot(px - bx, py - by);
		RealType t = c1 / c2;
		return std::hypot(px - (ax + t * vx), py - (ay + t * vy));
	}

	struct BoneOverlayEndpoints
	{
		IntType tlId = null_;
		IntType parentBoneIdx = -1;
		VecType p0;
		VecType p1;
		RealType visualLen = 4.0;
		bool visible = false;
		bool isSelected = false;
		bool isLocked = false;
	};

	static void BuildBoneOverlayEndpoints(const ExternalRigModel& rig, const QVector<IntType>& boneTls, QVector<BoneOverlayEndpoints>& outBones)
	{
		const int n = rig.bones.size();
		outBones.resize(n);
		// Count non-hidden child bones per parent so single-child parents connect head->childHead seamlessly
		QVector<QVector<int>> childrenOf(n);
		for (int i = 0; i < n; i++)
		{
			IntType btl = boneTls[i];
			outBones[i].tlId = btl;
			outBones[i].parentBoneIdx = rig.bones[i].parentIndex;
			if (btl <= 0 || !instance_exists(btl))
				continue;
			obj_timeline* bObj = ObjType(obj_timeline, btl);
			outBones[i].isSelected = (bObj->selected > 0);
			outBones[i].isLocked = (bObj->lock > 0);
			if ((bObj->hide > 0 || !bObj->value_inherit.Value(e_value_VISIBLE)) && !outBones[i].isSelected)
				continue;
			outBones[i].visible = true;
			outBones[i].p0 = matrix_position(bObj->matrix_render);
			if (rig.bones[i].parentIndex >= 0 && rig.bones[i].parentIndex < n)
				childrenOf[rig.bones[i].parentIndex].append(i);
		}

		for (int i = 0; i < n; i++)
		{
			if (!outBones[i].visible)
				continue;
			obj_timeline* bObj = ObjType(obj_timeline, outBones[i].tlId);
			VecType tip = point3D_mul_matrix(rig.bones[i].localTip, bObj->matrix_render);
			if (!childrenOf[i].isEmpty())
			{
				// Aim directly at child bone centroid if child is not sitting on the exact same joint origin
				VecType sumChild = vec3(0, 0, 0);
				int cnt = 0;
				for (int cIdx : childrenOf[i])
				{
					if (outBones[cIdx].visible)
					{
						sumChild = vec3_add(sumChild, outBones[cIdx].p0);
						cnt++;
					}
				}
				if (cnt > 0)
				{
					VecType avgChild = vec3_mul(sumChild, 1.0 / (RealType)cnt);
					if (point3D_distance(outBones[i].p0, avgChild) > 0.35)
						tip = avgChild;
				}
			}
			RealType d = point3D_distance(outBones[i].p0, tip);
			if (d < 0.35)
			{
				RealType fallback = std::max(2.0, (double)rig.modelRadius * 0.08);
				tip = point3D_mul_matrix(point3D(0.0, 0.0, fallback), bObj->matrix_render);
				d = point3D_distance(outBones[i].p0, tip);
			}
			outBones[i].p1 = tip;
			outBones[i].visualLen = std::max(0.5, (double)d);
		}
	}

	static BoolType IsRigOrBoneSelected(IntType rootTlId, const QVector<IntType>& boneTls)
	{
		if (rootTlId > 0 && instance_exists(rootTlId) && ObjType(obj_timeline, rootTlId)->selected > 0)
			return true;
		for (IntType btl : boneTls)
		{
			if (btl > 0 && instance_exists(btl) && ObjType(obj_timeline, btl)->selected > 0)
				return true;
		}
		return false;
	}

	void ext_rig_draw_overlays(ScopeAny self, IntType view, IntType tlId)
	{
		if (!g_setting_gizmo_custom_bones || tlId == null_ || !instance_exists(tlId))
			return;
		obj_timeline* tlObj = ObjType(obj_timeline, tlId);
		if (!tlObj || tlObj->type != e_tl_type_MODEL)
			return;
		auto rig = ext_rig_get_model_for_temp(tlObj->temp);
		if (!rig || rig->bones.isEmpty())
			return;

		QVector<IntType> boneTls;
		CollectBoneTimelineIds(tlId, *rig, boneTls);

		const bool isAnySelected = IsRigOrBoneSelected(tlId, boneTls);
		if (!g_ext_rig_always_show && !isAnySelected)
			return;

		QVector<BoneOverlayEndpoints> bones;
		BuildBoneOverlayEndpoints(*rig, boneTls, bones);

		// Update live hover bone if mouse is inside this viewport
		if (ObjType(obj_view, view)->mouseon && sBool(content_mouseon))
		{
			RealType mx = gmlGlobal::mouse_x - global::_app->content_x;
			RealType my = gmlGlobal::mouse_y - global::_app->content_y;
			IntType hovered = null_;
			RealType bestScore = 1e9;
			const RealType hitRad = std::clamp(11.0 * (double)g_ext_rig_bone_size, 7.0, 22.0);
			for (const BoneOverlayEndpoints& b : bones)
			{
				if (!b.visible)
					continue;
				ArrType p0_2d = view_shape_project(b.p0);
				if (global::point3D_project_error)
					continue;
				ArrType p1_2d = view_shape_project(b.p1);
				RealType d2d = global::point3D_project_error
					? std::hypot((double)RealType(mx - p0_2d.Value(X_)), (double)RealType(my - p0_2d.Value(Y_)))
					: DistPointToSegment2D(mx, my, p0_2d.Value(X_), p0_2d.Value(Y_), p1_2d.Value(X_), p1_2d.Value(Y_));
				RealType jointD = std::hypot((double)RealType(mx - p0_2d.Value(X_)), (double)RealType(my - p0_2d.Value(Y_))) * 0.7;
				RealType dist2d = std::min(d2d, jointD);
				if (dist2d <= hitRad)
				{
					RealType camDist = point3D_distance(global::cam_from, b.p0);
					RealType score = dist2d * 4.0 + camDist * 0.05;
					if (score < bestScore)
					{
						bestScore = score;
						hovered = b.tlId;
					}
				}
			}
			g_ext_rig_hovered_tl = hovered;
		}

		IntType colNormal   = make_color_rgb(100, 200, 255);
		IntType colRoot     = make_color_rgb(165, 225, 255);
		IntType colSelected = make_color_rgb(255, 220, 75);
		IntType colHover    = make_color_rgb(120, 250, 255);
		IntType colJoint    = make_color_rgb(255, 255, 255);
		IntType colLocked   = make_color_rgb(185, 95, 110);
		IntType colLink     = make_color_rgb(130, 165, 205);

		const RealType sz = std::clamp((double)g_ext_rig_bone_size, 0.25, 3.0);

		for (int i = 0; i < bones.size(); i++)
		{
			const BoneOverlayEndpoints& b = bones[i];
			if (!b.visible)
				continue;

			// Thin parent-child relationship link when bone head is offset from parent bone tip
			if (b.parentBoneIdx >= 0 && b.parentBoneIdx < bones.size() && bones[b.parentBoneIdx].visible)
			{
				const BoneOverlayEndpoints& pb = bones[b.parentBoneIdx];
				if (point3D_distance(pb.p0, b.p0) > 0.35 && point3D_distance(pb.p1, b.p0) > 0.35)
				{
					draw_set_color(colLink);
					view_shape_line(pb.p0, b.p0);
				}
			}

			IntType bCol = (b.parentBoneIdx < 0) ? colRoot : colNormal;
			if (b.isLocked) bCol = colLocked;
			if (b.tlId == g_ext_rig_hovered_tl) bCol = colHover;
			if (b.isSelected) bCol = colSelected;

			draw_set_color(bCol);
			if (g_ext_rig_bone_style == 0) // Octahedron
			{
				DrawBoneWireOctahedron(b.p0, b.p1, b.visualLen, sz);
				draw_set_color(b.isSelected ? make_color_rgb(100, 245, 255) : colJoint);
				DrawBoneJointDiamond(b.p0, std::clamp(b.visualLen * 0.08 * sz, 0.35 * sz, 1.8 * sz));
			}
			else if (g_ext_rig_bone_style == 1) // Stick
			{
				view_shape_line(b.p0, b.p1);
				draw_set_color(b.isSelected ? make_color_rgb(100, 245, 255) : bCol);
				DrawBoneJointDiamond(b.p0, std::clamp(b.visualLen * 0.09 * sz, 0.4 * sz, 2.0 * sz));
				DrawBoneJointDiamond(b.p1, std::clamp(b.visualLen * 0.04 * sz, 0.2 * sz, 0.9 * sz));
			}
			else // Joint Spheres
			{
				RealType jRad = std::clamp(b.visualLen * 0.14 * sz, 0.55 * sz, 3.2 * sz);
				view_shape_circle({ b.p0, jRad });
				DrawBoneJointDiamond(b.p0, jRad * 0.55);
				draw_set_color(colLink);
				view_shape_line(b.p0, b.p1);
			}
		}
	}

	IntType ext_rig_pick_bone(ScopeAny self, RealType mouseLocalX, RealType mouseLocalY)
	{
		(void)self;
		if (!g_setting_gizmo_custom_bones || !g_ext_rig_xray_pick)
			return null_;

		const RealType hitRad = std::clamp(12.0 * (double)g_ext_rig_bone_size, 8.0, 24.0);
		const bool allowLocked = keyboard_check(vk_control);

		struct PickCandidate
		{
			IntType boneTlId = null_;
			RealType dist2d = 1e9;
			RealType camDist = 1e9;
			bool fromSelectedRig = false;
		};
		PickCandidate best;

		withAll (obj_timeline, noone)
		{
			if (self->type != e_tl_type_MODEL || self->hide > 0 || !self->value_inherit.Value(e_value_VISIBLE))
				continue;
			auto rig = ext_rig_get_model_for_temp(self->temp);
			if (!rig || rig->bones.isEmpty())
				continue;

			QVector<IntType> boneTls;
			CollectBoneTimelineIds(self->id, *rig, boneTls);

			const bool isAnySelected = IsRigOrBoneSelected(self->id, boneTls);
			if (!g_ext_rig_always_show && !isAnySelected)
				continue;

			QVector<BoneOverlayEndpoints> bones;
			BuildBoneOverlayEndpoints(*rig, boneTls, bones);

			for (const BoneOverlayEndpoints& b : bones)
			{
				if (!b.visible)
					continue;
				if (b.isLocked && !allowLocked)
					continue;
				ArrType p0_2d = view_shape_project(b.p0);
				if (global::point3D_project_error)
					continue;
				ArrType p1_2d = view_shape_project(b.p1);
				RealType dSeg = global::point3D_project_error
					? std::hypot((double)RealType(mouseLocalX - p0_2d.Value(X_)), (double)RealType(mouseLocalY - p0_2d.Value(Y_)))
					: DistPointToSegment2D(mouseLocalX, mouseLocalY, p0_2d.Value(X_), p0_2d.Value(Y_), p1_2d.Value(X_), p1_2d.Value(Y_));
				RealType dJoint = std::hypot((double)RealType(mouseLocalX - p0_2d.Value(X_)), (double)RealType(mouseLocalY - p0_2d.Value(Y_))) * 0.72;
				RealType dist2d = std::min(dSeg, dJoint);
				if (dist2d > hitRad)
					continue;

				RealType camDist = point3D_distance(global::cam_from, b.p0);
				bool better = false;
				if (best.boneTlId == null_)
					better = true;
				else if (isAnySelected != best.fromSelectedRig)
					better = isAnySelected;
				else if (std::abs(dist2d - best.dist2d) > 3.5)
					better = (dist2d < best.dist2d);
				else
					better = (camDist < best.camDist);

				if (better)
				{
					best.boneTlId = b.tlId;
					best.dist2d = dist2d;
					best.camDist = camDist;
					best.fromSelectedRig = isAnySelected;
				}
			}
		}

		return best.boneTlId;
	}

	// =========================================================================
	// Pose QoL Actions & Atomic Undo/Redo History
	// =========================================================================
	static IntType FindKfAtPos(IntType tlId, RealType pos)
	{
		if (tlId == null_ || !instance_exists(tlId))
			return null_;
		obj_timeline* tlObj = ObjType(obj_timeline, tlId);
		if (!tlObj || !ds_list_valid(tlObj->keyframe_list))
			return null_;
		for (IntType k = 0; k < ds_list_size(tlObj->keyframe_list); k++)
		{
			IntType kf = (IntType)DsList(tlObj->keyframe_list).Value(k);
			if (std::abs((RealType)ObjType(obj_keyframe, kf)->position - pos) < 0.001)
				return kf;
		}
		return null_;
	}

	static void ReadPose9(IntType tlId, RealType out[9])
	{
		obj_timeline* t = ObjType(obj_timeline, tlId);
		out[0] = t->value.Value(e_value_POS_X);
		out[1] = t->value.Value(e_value_POS_Y);
		out[2] = t->value.Value(e_value_POS_Z);
		out[3] = t->value.Value(e_value_ROT_X);
		out[4] = t->value.Value(e_value_ROT_Y);
		out[5] = t->value.Value(e_value_ROT_Z);
		out[6] = t->value.Value(e_value_SCA_X);
		out[7] = t->value.Value(e_value_SCA_Y);
		out[8] = t->value.Value(e_value_SCA_Z);
	}

	static void WritePose9ToKfAndTl(IntType tlId, IntType kfId, const RealType vals[9])
	{
		static const IntType vids[9] = {
			e_value_POS_X, e_value_POS_Y, e_value_POS_Z,
			e_value_ROT_X, e_value_ROT_Y, e_value_ROT_Z,
			e_value_SCA_X, e_value_SCA_Y, e_value_SCA_Z
		};
		obj_timeline* t = ObjType(obj_timeline, tlId);
		obj_keyframe* k = ObjType(obj_keyframe, kfId);
		for (int i = 0; i < 9; i++)
		{
			VarType clamped = tl_value_clamp(vids[i], vals[i]);
			if (k) k->value[vids[i]] = clamped;
			if (t) t->value[vids[i]] = clamped;
		}
		if (t) t->update_matrix = true;
	}

	static void PushRigHistoryRecord(ScopeAny self, const ExtRigHistoryRecord& rec)
	{
		if (rec.entries.isEmpty())
			return;
		withOne (app, global::_app->id, self->id)
		{
			history_pop(ScopeAny(self));
			history_push(ScopeAny(self));
			IntType hobj = new_history(kScriptIdRigHistory);
			g_extRigHistoryMap[hobj] = rec;
			self->history[IntType(0)] = hobj;
			self->history_resource_update = true;
		}
		tl_update_length();
		tl_update_matrix(self);
		withOne (app, global::_app->id, self->id)
			app_update_tl_edit(ScopeAny(self));
		global::render_samples = -IntType(1);
	}

	void ext_rig_action_history(ScopeAny self)
	{
		if (!g_extRigHistoryMap.contains((IntType)global::history_data))
			return;
		const ExtRigHistoryRecord& rec = g_extRigHistoryMap[(IntType)global::history_data];
		const BoolType isUndo = (global::_app->history_undo > 0);
		static const IntType vids[9] = {
			e_value_POS_X, e_value_POS_Y, e_value_POS_Z,
			e_value_ROT_X, e_value_ROT_Y, e_value_ROT_Z,
			e_value_SCA_X, e_value_SCA_Y, e_value_SCA_Z
		};

		for (const ExtRigKfPoseSnapshot& snap : rec.entries)
		{
			IntType tlId = (IntType)save_id_find(snap.tlSaveId);
			if (tlId == null_ || !instance_exists(tlId))
				continue;
			IntType kfId = FindKfAtPos(tlId, snap.pos);

			if (isUndo)
			{
				if (!snap.hadKfBefore)
				{
					if (kfId != null_ && instance_exists(kfId))
					{
						if (snap.hasMorphUpdates)
						{
							for (auto it = snap.newMorphs.constBegin(); it != snap.newMorphs.constEnd(); ++it)
								tl_ext_set_morph_weight_at_kf(self, tlId, kfId, it.key(), 0.0, true, true);
						}
						if (ObjType(obj_keyframe, kfId)->selected > 0)
							tl_keyframe_deselect(kfId);
						withOne (obj_keyframe, kfId, self->id)
							instance_destroy(ScopeAny(self));
					}
				}
				else
				{
					if (kfId == null_ && snap.deleteOnRedo)
					{
						withOne (obj_timeline, tlId, self->id)
							kfId = tl_keyframe_add(ScopeAny(self), snap.pos);
					}
					if (kfId != null_)
					{
						obj_keyframe* k = ObjType(obj_keyframe, kfId);
						for (int i = 0; i < 9; i++)
							k->value[vids[i]] = snap.oldVals[i];
						if (snap.hasMorphUpdates)
						{
							for (auto it = snap.oldMorphs.constBegin(); it != snap.oldMorphs.constEnd(); ++it)
								tl_ext_set_morph_weight_at_kf(self, tlId, kfId, it.key(), it.value(), true, snap.eraseNewMorphsOnUndo && !snap.oldMorphs.contains(it.key()));
							if (snap.eraseNewMorphsOnUndo)
							{
								for (auto it = snap.newMorphs.constBegin(); it != snap.newMorphs.constEnd(); ++it)
									if (!snap.oldMorphs.contains(it.key()))
										tl_ext_set_morph_weight_at_kf(self, tlId, kfId, it.key(), 0.0, true, true);
							}
						}
					}
				}
			}
			else // Redo
			{
				if (snap.deleteOnRedo)
				{
					if (kfId != null_ && instance_exists(kfId))
					{
						if (ObjType(obj_keyframe, kfId)->selected > 0)
							tl_keyframe_deselect(kfId);
						withOne (obj_keyframe, kfId, self->id)
							instance_destroy(ScopeAny(self));
					}
				}
				else
				{
					if (kfId == null_)
					{
						withOne (obj_timeline, tlId, self->id)
							kfId = tl_keyframe_add(ScopeAny(self), snap.pos);
					}
					if (kfId != null_)
					{
						obj_keyframe* k = ObjType(obj_keyframe, kfId);
						for (int i = 0; i < 9; i++)
							k->value[vids[i]] = snap.newVals[i];
						if (snap.hasMorphUpdates)
						{
							for (auto it = snap.newMorphs.constBegin(); it != snap.newMorphs.constEnd(); ++it)
								tl_ext_set_morph_weight_at_kf(self, tlId, kfId, it.key(), it.value(), false, false);
						}
					}
				}
			}

			withOne (obj_timeline, tlId, self->id)
			{
				tl_update_values(ScopeAny(self));
				self->update_matrix = true;
			}
		}

		tl_update_length();
		tl_update_matrix(self);
		withOne (app, global::_app->id, self->id)
			app_update_tl_edit(ScopeAny(self));
		global::render_samples = -IntType(1);
	}

	void ext_rig_action_reset_bone(ScopeAny self)
	{
		if (global::tl_edit == null_)
			return;
		withOne (app, global::_app->id, self->id)
		{
			action_tl_play_break(ScopeAny(self));
			global::_app->timeline_marker = round(global::_app->timeline_marker);
		}
		RealType marker = (RealType)global::_app->timeline_marker;

		ExtRigHistoryRecord rec;
		withAll (obj_timeline, self->id)
		{
			if (!(self->selected > 0) || !ext_rig_is_bone_tl(self->id))
				continue;
			ExtRigKfPoseSnapshot snap;
			snap.tlSaveId = save_id_get(self->id);
			snap.pos = marker;
			IntType kfId = FindKfAtPos(self->id, marker);
			snap.hadKfBefore = (kfId != null_);
			if (kfId != null_)
			{
				obj_keyframe* k = ObjType(obj_keyframe, kfId);
				snap.oldVals[0] = k->value.Value(e_value_POS_X); snap.oldVals[1] = k->value.Value(e_value_POS_Y); snap.oldVals[2] = k->value.Value(e_value_POS_Z);
				snap.oldVals[3] = k->value.Value(e_value_ROT_X); snap.oldVals[4] = k->value.Value(e_value_ROT_Y); snap.oldVals[5] = k->value.Value(e_value_ROT_Z);
				snap.oldVals[6] = k->value.Value(e_value_SCA_X); snap.oldVals[7] = k->value.Value(e_value_SCA_Y); snap.oldVals[8] = k->value.Value(e_value_SCA_Z);
			}
			else
			{
				ReadPose9(self->id, snap.oldVals);
				kfId = tl_keyframe_add(ScopeAny(self), marker);
			}
			RealType zeroPose[9] = { 0, 0, 0, 0, 0, 0, 1, 1, 1 };
			memcpy(snap.newVals, zeroPose, sizeof(zeroPose));
			WritePose9ToKfAndTl(self->id, kfId, snap.newVals);
			tl_update_values(ScopeAny(self));
			rec.entries.append(snap);
		}
		PushRigHistoryRecord(self, rec);
	}

	void ext_rig_action_reset_pose(ScopeAny self)
	{
		IntType rootTlId = ext_rig_get_root_tl(global::tl_edit);
		auto rig = ext_rig_get_model_for_tl(rootTlId);
		if (rootTlId == null_ || !rig)
			return;

		withOne (app, global::_app->id, self->id)
		{
			action_tl_play_break(ScopeAny(self));
			global::_app->timeline_marker = round(global::_app->timeline_marker);
		}
		RealType marker = (RealType)global::_app->timeline_marker;

		QVector<IntType> boneTls;
		CollectBoneTimelineIds(rootTlId, *rig, boneTls);

		ExtRigHistoryRecord rec;
		RealType zeroPose[9] = { 0, 0, 0, 0, 0, 0, 1, 1, 1 };

		for (IntType btl : boneTls)
		{
			if (btl <= 0 || !instance_exists(btl))
				continue;
			// Skip if already at rest pose and no keyframe exists at marker
			IntType kfId = FindKfAtPos(btl, marker);
			RealType cur[9];
			ReadPose9(btl, cur);
			bool isNonZero = false;
			for (int i = 0; i < 9; i++)
				if (std::abs(cur[i] - zeroPose[i]) > 1e-4) { isNonZero = true; break; }
			if (!isNonZero && kfId == null_)
				continue;

			ExtRigKfPoseSnapshot snap;
			snap.tlSaveId = save_id_get(btl);
			snap.pos = marker;
			snap.hadKfBefore = (kfId != null_);
			if (kfId != null_)
			{
				obj_keyframe* k = ObjType(obj_keyframe, kfId);
				snap.oldVals[0] = k->value.Value(e_value_POS_X); snap.oldVals[1] = k->value.Value(e_value_POS_Y); snap.oldVals[2] = k->value.Value(e_value_POS_Z);
				snap.oldVals[3] = k->value.Value(e_value_ROT_X); snap.oldVals[4] = k->value.Value(e_value_ROT_Y); snap.oldVals[5] = k->value.Value(e_value_ROT_Z);
				snap.oldVals[6] = k->value.Value(e_value_SCA_X); snap.oldVals[7] = k->value.Value(e_value_SCA_Y); snap.oldVals[8] = k->value.Value(e_value_SCA_Z);
			}
			else
			{
				memcpy(snap.oldVals, cur, sizeof(cur));
				withOne (obj_timeline, btl, self->id)
					kfId = tl_keyframe_add(ScopeAny(self), marker);
			}
			memcpy(snap.newVals, zeroPose, sizeof(zeroPose));
			WritePose9ToKfAndTl(btl, kfId, snap.newVals);
			withOne (obj_timeline, btl, self->id)
				tl_update_values(ScopeAny(self));
			rec.entries.append(snap);
		}
		PushRigHistoryRecord(self, rec);
	}

	static IntType FindMirrorPartnerBone(const ExternalRigModel& rig, int boneIdx)
	{
		const QString name = rig.bones[boneIdx].name;
		struct SwapRule { const char* a; const char* b; };
		static const SwapRule rules[] = {
			{ "Left", "Right" }, { "left", "right" }, { "LEFT", "RIGHT" },
			{ ".L", ".R" }, { ".l", ".r" },
			{ "_L", "_R" }, { "_l", "_r" },
			{ "-L", "-R" }, { "-l", "-r" }
		};
		for (const SwapRule& r : rules)
		{
			QString sa = QString::fromLatin1(r.a);
			QString sb = QString::fromLatin1(r.b);
			if (name.contains(sa))
			{
				QString cand = name;
				cand.replace(sa, sb);
				if (rig.boneNameToIndex.contains(cand))
					return rig.boneNameToIndex[cand];
			}
			if (name.contains(sb))
			{
				QString cand = name;
				cand.replace(sb, sa);
				if (rig.boneNameToIndex.contains(cand))
					return rig.boneNameToIndex[cand];
			}
		}
		// Prefix forms like L_Arm / R_Arm or l_arm / r_arm
		static const SwapRule prefixRules[] = {
			{ "L_", "R_" }, { "l_", "r_" }, { "L-", "R-" }, { "l-", "r-" }, { "L.", "R." }, { "l.", "r." }
		};
		for (const SwapRule& r : prefixRules)
		{
			QString pa = QString::fromLatin1(r.a);
			QString pb = QString::fromLatin1(r.b);
			if (name.startsWith(pa))
			{
				QString cand = pb + name.mid(pa.size());
				if (rig.boneNameToIndex.contains(cand))
					return rig.boneNameToIndex[cand];
			}
			if (name.startsWith(pb))
			{
				QString cand = pa + name.mid(pb.size());
				if (rig.boneNameToIndex.contains(cand))
					return rig.boneNameToIndex[cand];
			}
		}
		return boneIdx; // Center / unpaired bone mirrors in-place
	}

	static Matrix ReflectXColConjugate(const Matrix& M)
	{
		// R_x * M_col * R_x flips X coordinate in both input and output without introducing reflection (det = +1)
		Matrix R = M;
		R.m[1] = -M.m[1]; R.m[2] = -M.m[2];
		R.m[4] = -M.m[4]; R.m[8] = -M.m[8];
		R.m[12] = -M.m[12];
		return R;
	}

	void ext_rig_action_mirror_pose(ScopeAny self)
	{
		IntType rootTlId = ext_rig_get_root_tl(global::tl_edit);
		auto rig = ext_rig_get_model_for_tl(rootTlId);
		if (rootTlId == null_ || !rig || rig->bones.isEmpty())
			return;

		withOne (app, global::_app->id, self->id)
		{
			action_tl_play_break(ScopeAny(self));
			global::_app->timeline_marker = round(global::_app->timeline_marker);
		}
		RealType marker = (RealType)global::_app->timeline_marker;

		QVector<IntType> boneTls;
		CollectBoneTimelineIds(rootTlId, *rig, boneTls);

		obj_timeline* rootObj = ObjType(obj_timeline, rootTlId);
		Matrix rootInv = rootObj->matrix_render.matrix.GetInversed();
		const int n = rig->bones.size();

		QVector<Matrix> oldWorld(n, Matrix::Identity());
		for (int i = 0; i < n; i++)
		{
			IntType btl = boneTls[i];
			if (btl > 0 && instance_exists(btl))
				oldWorld[i] = ObjType(obj_timeline, btl)->matrix_render.matrix * rootInv;
			else
				oldWorld[i] = rig->bones[i].restWorld;
		}

		// Mirror world displacements relative to each bone's rest pose across root X=0
		QVector<Matrix> newWorld(n, Matrix::Identity());
		for (int b = 0; b < n; b++)
		{
			int a = FindMirrorPartnerBone(*rig, b);
			// In column-vector convention, D_world * restWorld_A = oldWorld_A => D_world = oldWorld_A * invRestWorld_A.
			// In CppProject::Matrix::operator* (reversed order): restWorld_A^-1 * oldWorld_A
			Matrix dWorld = rig->bones[a].invRestWorld * oldWorld[a];
			Matrix dMirrored = ReflectXColConjugate(dWorld);
			newWorld[b] = rig->bones[b].restWorld * dMirrored;
		}

		ExtRigHistoryRecord rec;
		for (int b = 0; b < n; b++)
		{
			IntType btl = boneTls[b];
			if (btl <= 0 || !instance_exists(btl))
				continue;

			Matrix parNewWorld = Matrix::Identity();
			if (rig->bones[b].parentIndex >= 0 && rig->bones[b].parentIndex < n)
				parNewWorld = newWorld[rig->bones[b].parentIndex];

			// localAnim * restLocal * parNewWorld = newWorld  =>  deltaLocal = newWorld * parNewWorld^-1 * restLocal^-1
			Matrix animLocal = newWorld[b] * parNewWorld.GetInversed();
			Matrix deltaLocal = animLocal * rig->bones[b].restLocal.GetInversed();
			VecType pos, rotDeg, sca;
			ExtRigDecomposeToMineImatorTRS(deltaLocal, pos, rotDeg, sca);

			RealType targetVals[9] = {
				(std::abs(pos.x) < 1e-4) ? 0.0 : pos.x,
				(std::abs(pos.y) < 1e-4) ? 0.0 : pos.y,
				(std::abs(pos.z) < 1e-4) ? 0.0 : pos.z,
				(std::abs(rotDeg.x) < 1e-4) ? 0.0 : rotDeg.x,
				(std::abs(rotDeg.y) < 1e-4) ? 0.0 : rotDeg.y,
				(std::abs(rotDeg.z) < 1e-4) ? 0.0 : rotDeg.z,
				(std::abs(sca.x - 1.0) < 1e-4) ? 1.0 : sca.x,
				(std::abs(sca.y - 1.0) < 1e-4) ? 1.0 : sca.y,
				(std::abs(sca.z - 1.0) < 1e-4) ? 1.0 : sca.z
			};

			RealType oldVals[9];
			ReadPose9(btl, oldVals);
			IntType kfId = FindKfAtPos(btl, marker);
			bool changed = false;
			for (int i = 0; i < 9; i++)
				if (std::abs(oldVals[i] - targetVals[i]) > 1e-3) { changed = true; break; }
			if (!changed && kfId == null_)
				continue;

			ExtRigKfPoseSnapshot snap;
			snap.tlSaveId = save_id_get(btl);
			snap.pos = marker;
			snap.hadKfBefore = (kfId != null_);
			if (kfId != null_)
			{
				obj_keyframe* k = ObjType(obj_keyframe, kfId);
				snap.oldVals[0] = k->value.Value(e_value_POS_X); snap.oldVals[1] = k->value.Value(e_value_POS_Y); snap.oldVals[2] = k->value.Value(e_value_POS_Z);
				snap.oldVals[3] = k->value.Value(e_value_ROT_X); snap.oldVals[4] = k->value.Value(e_value_ROT_Y); snap.oldVals[5] = k->value.Value(e_value_ROT_Z);
				snap.oldVals[6] = k->value.Value(e_value_SCA_X); snap.oldVals[7] = k->value.Value(e_value_SCA_Y); snap.oldVals[8] = k->value.Value(e_value_SCA_Z);
			}
			else
			{
				memcpy(snap.oldVals, oldVals, sizeof(oldVals));
				withOne (obj_timeline, btl, self->id)
					kfId = tl_keyframe_add(ScopeAny(self), marker);
			}
			memcpy(snap.newVals, targetVals, sizeof(targetVals));
			WritePose9ToKfAndTl(btl, kfId, snap.newVals);
			withOne (obj_timeline, btl, self->id)
				tl_update_values(ScopeAny(self));
			rec.entries.append(snap);
		}
		PushRigHistoryRecord(self, rec);
	}

	void ext_rig_action_expand_bones(ScopeAny self, BoolType expand)
	{
		IntType rootTlId = ext_rig_get_root_tl(global::tl_edit);
		auto rig = ext_rig_get_model_for_tl(rootTlId);
		if (rootTlId == null_ || !rig)
			return;
		ObjType(obj_timeline, rootTlId)->tree_extend = expand;
		QVector<IntType> boneTls;
		CollectBoneTimelineIds(rootTlId, *rig, boneTls);
		for (IntType btl : boneTls)
		{
			if (btl > 0 && instance_exists(btl))
				ObjType(obj_timeline, btl)->tree_extend = expand;
		}
		withOne (app, global::_app->id, self->id)
			tl_update_list(ScopeAny(self));
	}

	// =========================================================================
	// Embedded Animation Keyframe Importer (glTF / GLB / Blockbench)
	// =========================================================================
	static QVector<RealType> EvalTrackAt(const ExtRigAnimTrack& tr, double tSec, int compCount)
	{
		QVector<RealType> res(compCount, 0.0);
		if (tr.times.isEmpty() || tr.values.isEmpty())
			return res;
		const int n = std::min(tr.times.size(), tr.values.size());
		auto extractVal = [&](int idx, QVector<RealType>& out) {
			const QVector<RealType>& v = tr.values[idx];
			if (tr.interp == 2 && v.size() >= compCount * 3) // CUBICSPLINE [inTangent, value, outTangent]
			{
				for (int c = 0; c < compCount; c++) out[c] = v[compCount + c];
			}
			else
			{
				for (int c = 0; c < std::min(compCount, v.size()); c++) out[c] = v[c];
			}
		};

		if (tSec <= (double)tr.times[0] || n == 1)
		{
			extractVal(0, res);
			return res;
		}
		if (tSec >= (double)tr.times[n - 1])
		{
			extractVal(n - 1, res);
			return res;
		}

		// Binary search upper interval
		int lo = 0, hi = n - 1;
		while (lo + 1 < hi)
		{
			int mid = (lo + hi) / 2;
			if ((double)tr.times[mid] <= tSec) lo = mid;
			else hi = mid;
		}
		double t0 = (double)tr.times[lo];
		double t1 = (double)tr.times[hi];
		double dt = t1 - t0;
		double alpha = (dt > 1e-7) ? std::clamp((tSec - t0) / dt, 0.0, 1.0) : 0.0;

		if (tr.interp == 1 || alpha <= 1e-7) // STEP
		{
			extractVal(lo, res);
			return res;
		}
		if (alpha >= 1.0 - 1e-7)
		{
			extractVal(hi, res);
			return res;
		}

		QVector<RealType> v0(compCount, 0.0), v1(compCount, 0.0);
		extractVal(lo, v0);
		extractVal(hi, v1);

		if (tr.kind == ExtRigAnimTrack::Rotation && !tr.rotationIsEulerDeg && compCount == 4)
		{
			// Spherical linear interpolation for quaternions (shortest arc)
			double x0 = v0[0], y0 = v0[1], z0 = v0[2], w0 = v0[3];
			double x1 = v1[0], y1 = v1[1], z1 = v1[2], w1 = v1[3];
			double dot = x0 * x1 + y0 * y1 + z0 * z1 + w0 * w1;
			if (dot < 0.0) { x1 = -x1; y1 = -y1; z1 = -z1; w1 = -w1; dot = -dot; }
			double k0, k1;
			if (dot > 0.9995)
			{
				k0 = 1.0 - alpha; k1 = alpha;
			}
			else
			{
				double th = std::acos(std::clamp(dot, -1.0, 1.0));
				double s = std::sin(th);
				k0 = std::sin((1.0 - alpha) * th) / s;
				k1 = std::sin(alpha * th) / s;
			}
			double rx = k0 * x0 + k1 * x1, ry = k0 * y0 + k1 * y1, rz = k0 * z0 + k1 * z1, rw = k0 * w0 + k1 * w1;
			double l = std::sqrt(rx * rx + ry * ry + rz * rz + rw * rw);
			if (l > 1e-12) { rx /= l; ry /= l; rz /= l; rw /= l; }
			res[0] = rx; res[1] = ry; res[2] = rz; res[3] = rw;
			return res;
		}

		for (int c = 0; c < compCount; c++)
			res[c] = v0[c] + (v1[c] - v0[c]) * alpha;
		return res;
	}

	static double UnwrapAngleNear(double deg, double prevDeg)
	{
		while (deg - prevDeg > 180.0) deg -= 360.0;
		while (deg - prevDeg < -180.0) deg += 360.0;
		return deg;
	}

	void ext_rig_action_import_animation(ScopeAny self, IntType animIndex)
	{
		IntType rootTlId = ext_rig_get_root_tl(global::tl_edit);
		IntType reps = std::clamp((int)g_ext_rig_import_loops.value(rootTlId, 1), 1, 100);
		ext_rig_action_import_animation_for_tl(self, rootTlId, animIndex, reps, false, true);
	}

	void ext_rig_action_import_animation_for_tl(ScopeAny self, IntType rootTlId, IntType animIndex, IntType repeatCount, BoolType clearExisting, BoolType pushHistory)
	{
		auto rig = ext_rig_get_model_for_tl(rootTlId);
		if (rootTlId == null_ || !rig || rig->animations.isEmpty())
			return;
		if (animIndex < 0 || animIndex >= rig->animations.size())
			animIndex = 0;
		repeatCount = std::clamp((int)repeatCount, 1, 100);

		const ExtRigAnimation& clip = rig->animations[animIndex];
		if (clip.tracks.isEmpty())
			return;

		if (pushHistory)
		{
			withOne (app, global::_app->id, self->id)
			{
				action_tl_play_break(ScopeAny(self));
				global::_app->timeline_marker = round(global::_app->timeline_marker);
			}
		}
		const RealType baseStartTick = pushHistory ? (RealType)global::_app->timeline_marker : RealType(0);
		const double tempo = (global::_app && global::_app->project_tempo > 0) ? (double)global::_app->project_tempo : 24.0;
		const IntType clipDurTicks = std::max(IntType(1), (IntType)std::llround((double)clip.duration * tempo));
		const BoolType isBedrock = (rig->format == "bbmodel" && rig->modelFormat.startsWith("bedrock"));

		QVector<IntType> boneTls;
		CollectBoneTimelineIds(rootTlId, *rig, boneTls);

		ExtRigHistoryRecord rec;
		if (clearExisting)
		{
			for (IntType btl : boneTls)
			{
				if (btl <= 0 || !instance_exists(btl))
					continue;
				IntType kfList = ObjType(obj_timeline, btl)->keyframe_list;
				if (!ds_list_valid(kfList))
					continue;
				QVector<IntType> toDelete;
				for (IntType k = 0; k < ds_list_size(kfList); k++)
				{
					IntType kfId = (IntType)DsList(kfList).Value(k);
					if (kfId > 0 && instance_exists(kfId))
						toDelete.append(kfId);
				}
				for (IntType kfId : toDelete)
				{
					obj_keyframe* k = ObjType(obj_keyframe, kfId);
					ExtRigKfPoseSnapshot snap;
					snap.tlSaveId = save_id_get(btl);
					snap.pos = k->position;
					snap.hadKfBefore = true;
					snap.deleteOnRedo = true;
					snap.oldVals[0] = k->value.Value(e_value_POS_X); snap.oldVals[1] = k->value.Value(e_value_POS_Y); snap.oldVals[2] = k->value.Value(e_value_POS_Z);
					snap.oldVals[3] = k->value.Value(e_value_ROT_X); snap.oldVals[4] = k->value.Value(e_value_ROT_Y); snap.oldVals[5] = k->value.Value(e_value_ROT_Z);
					snap.oldVals[6] = k->value.Value(e_value_SCA_X); snap.oldVals[7] = k->value.Value(e_value_SCA_Y); snap.oldVals[8] = k->value.Value(e_value_SCA_Z);
					if (pushHistory)
						rec.entries.append(snap);
					if (k->selected > 0)
						tl_keyframe_deselect(kfId);
					withOne (obj_keyframe, kfId, self->id)
						instance_destroy(ScopeAny(self));
				}
			}
		}

		// Group tracks per bone (-1 = morph weights on root)
		QHash<IntType, QVector<const ExtRigAnimTrack*>> boneTracks;
		QVector<const ExtRigAnimTrack*> morphTracks;
		for (const ExtRigAnimTrack& tr : clip.tracks)
		{
			if (tr.kind == ExtRigAnimTrack::Weights)
				morphTracks.append(&tr);
			else if (tr.boneIndex >= 0 && tr.boneIndex < rig->bones.size())
				boneTracks[tr.boneIndex].append(&tr);
		}

		for (IntType rep = 0; rep < repeatCount; rep++)
		{
			const RealType startTick = baseStartTick + (RealType)(rep * clipDurTicks);

			// Import bone animation tracks
			for (auto it = boneTracks.constBegin(); it != boneTracks.constEnd(); ++it)
			{
				int bIdx = it.key();
				IntType btl = boneTls[bIdx];
				if (btl <= 0 || !instance_exists(btl))
					continue;

				const ExtRigBone& bone = rig->bones[bIdx];
				VecType restPos, restRotDeg, restSca;
				ExtRigDecomposeToMineImatorTRS(bone.restLocal, restPos, restRotDeg, restSca);
				VecType restPosOrig, restRotOrig, restScaOrig;
				ExtRigDecomposeToMineImatorTRS(bone.restLocalOrig, restPosOrig, restRotOrig, restScaOrig);

				// Collect unique Mine-imator integer tick offsets from track keyframe timestamps
				QSet<IntType> tickSet;
				const ExtRigAnimTrack* trT = nullptr;
				const ExtRigAnimTrack* trR = nullptr;
				const ExtRigAnimTrack* trS = nullptr;
				for (const ExtRigAnimTrack* tr : it.value())
				{
					if (tr->kind == ExtRigAnimTrack::Translation) trT = tr;
					else if (tr->kind == ExtRigAnimTrack::Rotation) trR = tr;
					else if (tr->kind == ExtRigAnimTrack::Scale) trS = tr;
					for (RealType tSec : tr->times)
						tickSet.insert((IntType)std::llround((double)tSec * tempo));
				}
				if (tickSet.isEmpty())
					tickSet.insert(0);

				QVector<IntType> ticks = QVector<IntType>::fromList(tickSet.values());
				std::sort(ticks.begin(), ticks.end());

				VecType prevRotDeg(0, 0, 0);
				bool hasPrevRot = false;

				for (IntType relTick : ticks)
				{
					double tSec = (double)relTick / tempo;
					RealType absTick = startTick + (RealType)relTick;
					Matrix animLocal;

					if (rig->format == "bbmodel")
					{
						// Blockbench animators specify additive keyframes directly relative to rest pivot & rotation!
						VecType posOff(0, 0, 0), rotOffYup(0, 0, 0), scaVal(1, 1, 1);
						if (trT)
						{
							QVector<RealType> tv = EvalTrackAt(*trT, tSec, 3);
							posOff = VecType(isBedrock ? -tv[0] : tv[0], tv[2], tv[1]);
						}
						if (trR)
						{
							QVector<RealType> rv = EvalTrackAt(*trR, tSec, 3);
							rotOffYup = VecType(isBedrock ? -rv[0] : rv[0], isBedrock ? -rv[1] : rv[1], rv[2]);
						}
						if (trS)
						{
							QVector<RealType> sv = EvalTrackAt(*trS, tSec, 3);
							scaVal = VecType(sv[0], sv[2], sv[1]);
						}
						Matrix deltaRot = ExtRigBuildBlockbenchLocalMat(VecType(0, 0, 0), rotOffYup);
						VecType deltaRotDeg = ExtRigMatrixToMineImatorEuler(deltaRot);
						if (hasPrevRot)
						{
							deltaRotDeg.x = UnwrapAngleNear(deltaRotDeg.x, prevRotDeg.x);
							deltaRotDeg.y = UnwrapAngleNear(deltaRotDeg.y, prevRotDeg.y);
							deltaRotDeg.z = UnwrapAngleNear(deltaRotDeg.z, prevRotDeg.z);
						}
						prevRotDeg = deltaRotDeg;
						hasPrevRot = true;

						RealType newVals[9] = {
							posOff.x, posOff.y, posOff.z,
							deltaRotDeg.x, deltaRotDeg.y, deltaRotDeg.z,
							std::max(0.0001, (double)scaVal.x), std::max(0.0001, (double)scaVal.y), std::max(0.0001, (double)scaVal.z)
						};

						IntType kfId = FindKfAtPos(btl, absTick);
						ExtRigKfPoseSnapshot snap;
						snap.tlSaveId = save_id_get(btl);
						snap.pos = absTick;
						snap.hadKfBefore = (kfId != null_);
						if (kfId != null_)
						{
							obj_keyframe* k = ObjType(obj_keyframe, kfId);
							snap.oldVals[0] = k->value.Value(e_value_POS_X); snap.oldVals[1] = k->value.Value(e_value_POS_Y); snap.oldVals[2] = k->value.Value(e_value_POS_Z);
							snap.oldVals[3] = k->value.Value(e_value_ROT_X); snap.oldVals[4] = k->value.Value(e_value_ROT_Y); snap.oldVals[5] = k->value.Value(e_value_ROT_Z);
							snap.oldVals[6] = k->value.Value(e_value_SCA_X); snap.oldVals[7] = k->value.Value(e_value_SCA_Y); snap.oldVals[8] = k->value.Value(e_value_SCA_Z);
						}
						else
						{
							ReadPose9(btl, snap.oldVals);
							withOne (obj_timeline, btl, self->id)
								kfId = tl_keyframe_add(ScopeAny(self), absTick);
						}
						memcpy(snap.newVals, newVals, sizeof(newVals));
						WritePose9ToKfAndTl(btl, kfId, snap.newVals);
						if (pushHistory)
							rec.entries.append(snap);
						continue;
					}

					// glTF / GLB TRS evaluation -> convert from original glTF local space to unit-bone local delta
					double tx = 0, ty = 0, tz = 0;
					double qx = 0, qy = 0, qz = 0, qw = 1;
					double sx = 1, sy = 1, sz = 1;
					if (trT)
					{
						QVector<RealType> tv = EvalTrackAt(*trT, tSec, 3);
						tx = tv[0]; ty = tv[1]; tz = tv[2];
					}
					else
					{
						tx = bone.restLocalOrig.m[12] / 16.0;
						tz = bone.restLocalOrig.m[13] / 16.0;
						ty = bone.restLocalOrig.m[14] / 16.0;
					}
					if (trR)
					{
						QVector<RealType> rv = EvalTrackAt(*trR, tSec, 4);
						qx = rv[0]; qy = rv[1]; qz = rv[2]; qw = rv[3];
					}
					if (trS)
					{
						QVector<RealType> sv = EvalTrackAt(*trS, tSec, 3);
						sx = sv[0]; sy = sv[1]; sz = sv[2];
					}

					Matrix animLocalOrig = bone.restLocalOrig;
					if (trR)
					{
						if (!trS)
						{
							double csx = std::sqrt(bone.restLocalOrig.m[0]*bone.restLocalOrig.m[0] + bone.restLocalOrig.m[1]*bone.restLocalOrig.m[1] + bone.restLocalOrig.m[2]*bone.restLocalOrig.m[2]);
							double csz = std::sqrt(bone.restLocalOrig.m[4]*bone.restLocalOrig.m[4] + bone.restLocalOrig.m[5]*bone.restLocalOrig.m[5] + bone.restLocalOrig.m[6]*bone.restLocalOrig.m[6]);
							double csy = std::sqrt(bone.restLocalOrig.m[8]*bone.restLocalOrig.m[8] + bone.restLocalOrig.m[9]*bone.restLocalOrig.m[9] + bone.restLocalOrig.m[10]*bone.restLocalOrig.m[10]);
							sx = (csx > 1e-7) ? csx : 1.0;
							sz = (csz > 1e-7) ? csz : 1.0;
							sy = (csy > 1e-7) ? csy : 1.0;
						}
						animLocalOrig = ExtRigBuildGltfTRSMat(tx, ty, tz, qx, qy, qz, qw, sx, sy, sz);
					}
					else
					{
						if (trS)
						{
							auto rescaleCol = [&](int cBase, double s) {
								double l = std::sqrt(animLocalOrig.m[cBase]*animLocalOrig.m[cBase] + animLocalOrig.m[cBase+1]*animLocalOrig.m[cBase+1] + animLocalOrig.m[cBase+2]*animLocalOrig.m[cBase+2]);
								if (l > 1e-7)
								{
									animLocalOrig.m[cBase]   = (animLocalOrig.m[cBase] / l) * s;
									animLocalOrig.m[cBase+1] = (animLocalOrig.m[cBase+1] / l) * s;
									animLocalOrig.m[cBase+2] = (animLocalOrig.m[cBase+2] / l) * s;
								}
							};
							rescaleCol(0, sx);
							rescaleCol(4, sz);
							rescaleCol(8, sy);
						}
						animLocalOrig.m[12] = tx * 16.0;
						animLocalOrig.m[13] = tz * 16.0;
						animLocalOrig.m[14] = ty * 16.0;
					}

					Matrix parentOrigFromUnit = (bone.parentIndex >= 0 && bone.parentIndex < rig->bones.size())
						? rig->bones[bone.parentIndex].origFromUnit
						: Matrix::Identity();
					Matrix animLocalUnit = (bone.origFromUnit.GetInversed() * animLocalOrig) * (bone.parentGapOrig * parentOrigFromUnit);
					Matrix deltaLocal = animLocalUnit * bone.restLocal.GetInversed();
					VecType dPos, dRotDeg, dSca;
					ExtRigDecomposeToMineImatorTRS(deltaLocal, dPos, dRotDeg, dSca);
					if (hasPrevRot)
					{
						dRotDeg.x = UnwrapAngleNear(dRotDeg.x, prevRotDeg.x);
						dRotDeg.y = UnwrapAngleNear(dRotDeg.y, prevRotDeg.y);
						dRotDeg.z = UnwrapAngleNear(dRotDeg.z, prevRotDeg.z);
					}
					prevRotDeg = dRotDeg;
					hasPrevRot = true;

					RealType newVals[9] = {
						(std::abs(dPos.x) < 1e-4) ? 0.0 : dPos.x,
						(std::abs(dPos.y) < 1e-4) ? 0.0 : dPos.y,
						(std::abs(dPos.z) < 1e-4) ? 0.0 : dPos.z,
						(std::abs(dRotDeg.x) < 1e-4) ? 0.0 : dRotDeg.x,
						(std::abs(dRotDeg.y) < 1e-4) ? 0.0 : dRotDeg.y,
						(std::abs(dRotDeg.z) < 1e-4) ? 0.0 : dRotDeg.z,
						(std::abs(dSca.x - 1.0) < 1e-4) ? 1.0 : dSca.x,
						(std::abs(dSca.y - 1.0) < 1e-4) ? 1.0 : dSca.y,
						(std::abs(dSca.z - 1.0) < 1e-4) ? 1.0 : dSca.z
					};

					IntType kfId = FindKfAtPos(btl, absTick);
					ExtRigKfPoseSnapshot snap;
					snap.tlSaveId = save_id_get(btl);
					snap.pos = absTick;
					snap.hadKfBefore = (kfId != null_);
					if (kfId != null_)
					{
						obj_keyframe* k = ObjType(obj_keyframe, kfId);
						snap.oldVals[0] = k->value.Value(e_value_POS_X); snap.oldVals[1] = k->value.Value(e_value_POS_Y); snap.oldVals[2] = k->value.Value(e_value_POS_Z);
						snap.oldVals[3] = k->value.Value(e_value_ROT_X); snap.oldVals[4] = k->value.Value(e_value_ROT_Y); snap.oldVals[5] = k->value.Value(e_value_ROT_Z);
						snap.oldVals[6] = k->value.Value(e_value_SCA_X); snap.oldVals[7] = k->value.Value(e_value_SCA_Y); snap.oldVals[8] = k->value.Value(e_value_SCA_Z);
					}
					else
					{
						ReadPose9(btl, snap.oldVals);
						withOne (obj_timeline, btl, self->id)
							kfId = tl_keyframe_add(ScopeAny(self), absTick);
					}
					memcpy(snap.newVals, newVals, sizeof(newVals));
					WritePose9ToKfAndTl(btl, kfId, snap.newVals);
					if (pushHistory)
						rec.entries.append(snap);
				}

				withOne (obj_timeline, btl, self->id)
					tl_update_values(ScopeAny(self));
			}

			// Import morph target weight tracks onto root timeline keyframes
			if (!morphTracks.isEmpty() && !rig->morphTargets.isEmpty())
			{
				const int numTargets = rig->morphTargets.size();
				QSet<IntType> morphTicks;
				for (const ExtRigAnimTrack* tr : morphTracks)
					for (RealType tSec : tr->times)
						morphTicks.insert((IntType)std::llround((double)tSec * tempo));
				if (morphTicks.isEmpty())
					morphTicks.insert(0);
				QVector<IntType> ticks = QVector<IntType>::fromList(morphTicks.values());
				std::sort(ticks.begin(), ticks.end());

				QStringList targetNames;
				QVector<RealType> defaults;
				for (const ExtRigMorphTarget& mt : rig->morphTargets)
				{
					targetNames.append(mt.name);
					defaults.append(mt.defaultWeight);
				}
				QVector<RealType> oldRootMorphs;
				tl_ext_get_morph_weights(rootTlId, targetNames, defaults, oldRootMorphs);

				for (IntType relTick : ticks)
				{
					double tSec = (double)relTick / tempo;
					RealType absTick = startTick + (RealType)relTick;
					IntType kfId = FindKfAtPos(rootTlId, absTick);

					ExtRigKfPoseSnapshot snap;
					snap.tlSaveId = save_id_get(rootTlId);
					snap.pos = absTick;
					snap.hadKfBefore = (kfId != null_);
					snap.hasMorphUpdates = true;
					snap.eraseNewMorphsOnUndo = true;

					if (kfId != null_)
					{
						obj_keyframe* k = ObjType(obj_keyframe, kfId);
						snap.oldVals[0] = k->value.Value(e_value_POS_X); snap.oldVals[1] = k->value.Value(e_value_POS_Y); snap.oldVals[2] = k->value.Value(e_value_POS_Z);
						snap.oldVals[3] = k->value.Value(e_value_ROT_X); snap.oldVals[4] = k->value.Value(e_value_ROT_Y); snap.oldVals[5] = k->value.Value(e_value_ROT_Z);
						snap.oldVals[6] = k->value.Value(e_value_SCA_X); snap.oldVals[7] = k->value.Value(e_value_SCA_Y); snap.oldVals[8] = k->value.Value(e_value_SCA_Z);
					}
					else
					{
						ReadPose9(rootTlId, snap.oldVals);
						withOne (obj_timeline, rootTlId, self->id)
							kfId = tl_keyframe_add(ScopeAny(self), absTick);
					}
					memcpy(snap.newVals, snap.oldVals, sizeof(snap.oldVals));

					for (int m = 0; m < numTargets; m++)
						snap.oldMorphs[rig->morphTargets[m].name] = (m < oldRootMorphs.size()) ? oldRootMorphs[m] : 0.0;

					const ExtRigAnimTrack* mTr = morphTracks[0];
					QVector<RealType> vals = EvalTrackAt(*mTr, tSec, numTargets);
					for (int m = 0; m < numTargets; m++)
					{
						RealType w = std::clamp((double)vals[m], 0.0, 1.0);
						const QString& tname = rig->morphTargets[m].name;
						snap.newMorphs[tname] = w;
						tl_ext_set_morph_weight_at_kf(self, rootTlId, kfId, tname, w, false, false);
					}
					if (pushHistory)
						rec.entries.append(snap);
				}
				withOne (obj_timeline, rootTlId, self->id)
					tl_update_values(ScopeAny(self));
			}
		}

		if (pushHistory)
			PushRigHistoryRecord(self, rec);
		else
			tl_update_length();
	}

	void ext_rig_action_reset_morphs(ScopeAny self)
	{
		IntType rootTlId = ext_rig_get_root_tl(global::tl_edit);
		auto rig = ext_rig_get_model_for_tl(rootTlId);
		if (rootTlId == null_ || !rig || rig->morphTargets.isEmpty())
			return;

		withOne (app, global::_app->id, self->id)
		{
			action_tl_play_break(ScopeAny(self));
			global::_app->timeline_marker = round(global::_app->timeline_marker);
		}
		RealType marker = (RealType)global::_app->timeline_marker;

		QStringList targetNames;
		QVector<RealType> defaults;
		for (const ExtRigMorphTarget& mt : rig->morphTargets)
		{
			targetNames.append(mt.name);
			defaults.append(mt.defaultWeight);
		}
		QVector<RealType> curWeights;
		tl_ext_get_morph_weights(rootTlId, targetNames, defaults, curWeights);

		IntType kfId = FindKfAtPos(rootTlId, marker);
		ExtRigKfPoseSnapshot snap;
		snap.tlSaveId = save_id_get(rootTlId);
		snap.pos = marker;
		snap.hadKfBefore = (kfId != null_);
		snap.hasMorphUpdates = true;
		if (kfId != null_)
		{
			obj_keyframe* k = ObjType(obj_keyframe, kfId);
			snap.oldVals[0] = k->value.Value(e_value_POS_X); snap.oldVals[1] = k->value.Value(e_value_POS_Y); snap.oldVals[2] = k->value.Value(e_value_POS_Z);
			snap.oldVals[3] = k->value.Value(e_value_ROT_X); snap.oldVals[4] = k->value.Value(e_value_ROT_Y); snap.oldVals[5] = k->value.Value(e_value_ROT_Z);
			snap.oldVals[6] = k->value.Value(e_value_SCA_X); snap.oldVals[7] = k->value.Value(e_value_SCA_Y); snap.oldVals[8] = k->value.Value(e_value_SCA_Z);
		}
		else
		{
			ReadPose9(rootTlId, snap.oldVals);
			withOne (obj_timeline, rootTlId, self->id)
				kfId = tl_keyframe_add(ScopeAny(self), marker);
		}
		memcpy(snap.newVals, snap.oldVals, sizeof(snap.oldVals));
		for (int m = 0; m < rig->morphTargets.size(); m++)
		{
			const QString& tname = rig->morphTargets[m].name;
			snap.oldMorphs[tname] = (m < curWeights.size()) ? curWeights[m] : 0.0;
			snap.newMorphs[tname] = defaults[m];
			tl_ext_set_morph_weight_at_kf(self, rootTlId, kfId, tname, defaults[m], false, false);
		}
		withOne (obj_timeline, rootTlId, self->id)
			tl_update_values(ScopeAny(self));

		ExtRigHistoryRecord rec;
		rec.entries.append(snap);
		PushRigHistoryRecord(self, rec);
	}
}
