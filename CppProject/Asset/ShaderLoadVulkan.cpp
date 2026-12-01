#include "Shader.hpp"

#include "AppHandler.hpp"
#include "Generated/Scripts.hpp"
#include "Render/GraphicsApiHandler.hpp"
#include "Render/RendererBackend.hpp"
#include "Render/Vertex.hpp"
#include "Render/VulkanContext.hpp"

#include <shaderc/shaderc.h>

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QLibrary>
#include <QMutex>
#include <QMutexLocker>
#include <QSaveFile>
#include <cmath>

namespace CppProject
{
	namespace
	{
		struct ShadercLoader
		{
			QMutex mutex;
			QLibrary lib;
			bool tried = false;
			bool ready = false;

			using FnCompilerInit = shaderc_compiler_t (*)(void);
			using FnCompilerRelease = void (*)(shaderc_compiler_t);
			using FnOptsInit = shaderc_compile_options_t (*)(void);
			using FnOptsRelease = void (*)(shaderc_compile_options_t);
			using FnOptsSetTargetEnv = void (*)(shaderc_compile_options_t, shaderc_target_env, uint32_t);
			using FnOptsSetOptLevel = void (*)(shaderc_compile_options_t, shaderc_optimization_level);
			using FnCompileSpv = shaderc_compilation_result_t (*)(const shaderc_compiler_t, const char*, size_t, shaderc_shader_kind, const char*, const char*, const shaderc_compile_options_t);
			using FnResStatus = shaderc_compilation_status (*)(const shaderc_compilation_result_t);
			using FnResBytes = const char* (*)(const shaderc_compilation_result_t);
			using FnResLength = size_t (*)(const shaderc_compilation_result_t);
			using FnResError = const char* (*)(const shaderc_compilation_result_t);
			using FnResRelease = void (*)(shaderc_compilation_result_t);

			FnCompilerInit pCompilerInit = nullptr;
			FnCompilerRelease pCompilerRelease = nullptr;
			FnOptsInit pOptsInit = nullptr;
			FnOptsRelease pOptsRelease = nullptr;
			FnOptsSetTargetEnv pOptsSetTargetEnv = nullptr;
			FnOptsSetOptLevel pOptsSetOptLevel = nullptr;
			FnCompileSpv pCompileSpv = nullptr;
			FnResStatus pResStatus = nullptr;
			FnResBytes pResBytes = nullptr;
			FnResLength pResLength = nullptr;
			FnResError pResError = nullptr;
			FnResRelease pResRelease = nullptr;

			shaderc_compiler_t compiler = nullptr;
			shaderc_compile_options_t options = nullptr;

			~ShadercLoader()
			{
				if (options && pOptsRelease)
					pOptsRelease(options);
				if (compiler && pCompilerRelease)
					pCompilerRelease(compiler);
				options = nullptr;
				compiler = nullptr;
			}

			bool EnsureReady()
			{
				QMutexLocker lock(&mutex);
				if (tried)
					return ready;
				tried = true;

				QString appDir = QCoreApplication::applicationDirPath();
				QStringList candidates;
			#if OS_WINDOWS
				candidates << (appDir + "/Data/shaderc_shared.dll")
					<< (appDir + "/shaderc_shared.dll")
					<< "Data/shaderc_shared.dll"
					<< "shaderc_shared.dll"
					<< "shaderc.dll";
			#elif OS_MAC
				candidates << (appDir + "/Data/libshaderc_shared.1.dylib")
					<< "Data/libshaderc_shared.1.dylib"
					<< "libshaderc_shared.1.dylib"
					<< "libshaderc.1.dylib";
			#else
				candidates << (appDir + "/Data/libshaderc.so.1")
					<< "Data/libshaderc.so.1"
					<< "libshaderc.so.1"
					<< "libshaderc_shared.so.1";
			#endif

				for (const QString& path : candidates)
				{
					lib.setFileName(path);
					if (lib.load())
						break;
				}
				if (!lib.isLoaded())
				{
					WARNING("Vulkan: could not load libshaderc shared library (" + lib.errorString() + ")");
					return false;
				}

				pCompilerInit = reinterpret_cast<FnCompilerInit>(lib.resolve("shaderc_compiler_initialize"));
				pCompilerRelease = reinterpret_cast<FnCompilerRelease>(lib.resolve("shaderc_compiler_release"));
				pOptsInit = reinterpret_cast<FnOptsInit>(lib.resolve("shaderc_compile_options_initialize"));
				pOptsRelease = reinterpret_cast<FnOptsRelease>(lib.resolve("shaderc_compile_options_release"));
				pOptsSetTargetEnv = reinterpret_cast<FnOptsSetTargetEnv>(lib.resolve("shaderc_compile_options_set_target_env"));
				pOptsSetOptLevel = reinterpret_cast<FnOptsSetOptLevel>(lib.resolve("shaderc_compile_options_set_optimization_level"));
				pCompileSpv = reinterpret_cast<FnCompileSpv>(lib.resolve("shaderc_compile_into_spv"));
				pResStatus = reinterpret_cast<FnResStatus>(lib.resolve("shaderc_result_get_compilation_status"));
				pResBytes = reinterpret_cast<FnResBytes>(lib.resolve("shaderc_result_get_bytes"));
				pResLength = reinterpret_cast<FnResLength>(lib.resolve("shaderc_result_get_length"));
				pResError = reinterpret_cast<FnResError>(lib.resolve("shaderc_result_get_error_message"));
				pResRelease = reinterpret_cast<FnResRelease>(lib.resolve("shaderc_result_release"));

				if (!pCompilerInit || !pCompilerRelease || !pOptsInit || !pOptsRelease ||
					!pOptsSetTargetEnv || !pOptsSetOptLevel || !pCompileSpv ||
					!pResStatus || !pResBytes || !pResLength || !pResError || !pResRelease)
				{
					WARNING("Vulkan: required symbols missing from libshaderc");
					lib.unload();
					return false;
				}

				compiler = pCompilerInit();
				options = pOptsInit();
				if (!compiler || !options)
				{
					WARNING("Vulkan: failed to initialize shaderc compiler/options");
					return false;
				}

				pOptsSetTargetEnv(options, shaderc_target_env_vulkan, shaderc_env_version_vulkan_1_1);
				pOptsSetOptLevel(options, shaderc_optimization_level_performance);
				ready = true;
				return true;
			}

			QByteArray Compile(const QString& tagName, const QString& glslSource, bool isVertex, QString* errOut)
			{
				if (!EnsureReady())
				{
					if (errOut) *errOut = QStringLiteral("shaderc compiler unavailable");
					return {};
				}

				QByteArray srcUtf8 = glslSource.toUtf8();
				QByteArray tagUtf8 = tagName.toUtf8();
				QMutexLocker lock(&mutex);
				shaderc_compilation_result_t res = pCompileSpv(
					compiler,
					srcUtf8.constData(),
					(size_t)srcUtf8.size(),
					isVertex ? shaderc_vertex_shader : shaderc_fragment_shader,
					tagUtf8.constData(),
					"main",
					options
				);
				if (!res)
				{
					if (errOut) *errOut = QStringLiteral("shaderc_compile_into_spv returned null");
					return {};
				}

				QByteArray spv;
				shaderc_compilation_status status = pResStatus(res);
				if (status == shaderc_compilation_status_success)
				{
					const char* bytes = pResBytes(res);
					size_t len = pResLength(res);
					if (bytes && len > 0)
						spv = QByteArray(bytes, (int)len);
				}
				else
				{
					const char* msg = pResError(res);
					if (errOut)
						*errOut = msg ? QString::fromUtf8(msg) : QStringLiteral("Unknown shaderc error");
				}
				pResRelease(res);
				return spv;
			}
		};

		ShadercLoader& GetShaderc()
		{
			static ShadercLoader s_loader;
			return s_loader;
		}

		bool IsValidSpv(const QByteArray& bytes)
		{
			return bytes.size() >= 16 &&
				(uchar)bytes[0] == 0x03 && (uchar)bytes[1] == 0x02 &&
				(uchar)bytes[2] == 0x23 && (uchar)bytes[3] == 0x07;
		}

		QByteArray TryReadSpvCache(const QString& path)
		{
			QFile file(path);
			if (!file.exists() || !file.open(QFile::ReadOnly))
				return {};
			QByteArray cached = file.readAll();
			return IsValidSpv(cached) ? cached : QByteArray();
		}

		QByteArray CompileStageSpv(const QString& shaderName, const QString& glslSource, bool isVertex, BoolType useCache, bool preparePackaged)
		{
			QString stageTag = shaderName + (isVertex ? ".vert" : ".frag");
			QString packagedDir = QCoreApplication::applicationDirPath() + "/Data/ShaderCache/Vulkan/";
			QString userDir = user_directory_get() + "ShaderCache/Vulkan/";

			QByteArray hashInput = QByteArray("vk_spv_v1\n") + stageTag.toUtf8() + QByteArray("\n") + glslSource.toUtf8();
			QString hex = QString::fromLatin1(QCryptographicHash::hash(hashInput, QCryptographicHash::Sha256).toHex());
			QString fileName = hex + ".spv";

			if (preparePackaged)
			{
				QByteArray cached = TryReadSpvCache(packagedDir + fileName);
				if (!cached.isEmpty())
					return cached;
			}
			else if (useCache)
			{
				// Prefer precompiled packaged SPIR-V (works with zero shaderc runtime cost)
				QByteArray cached = TryReadSpvCache(packagedDir + fileName);
				if (!cached.isEmpty())
					return cached;

				if (!App->checkStartup)
				{
					cached = TryReadSpvCache(userDir + fileName);
					if (!cached.isEmpty())
						return cached;
				}
			}

			DEBUG("Compiling Vulkan shader: " + shaderName + " (" + (isVertex ? "vert" : "frag") + ")");
			QString errMsg;
			QByteArray spv = GetShaderc().Compile(stageTag, glslSource, isVertex, &errMsg);
			if (!IsValidSpv(spv))
			{
				WARNING("Loading " + shaderName + " Vulkan " + (isVertex ? "vertex" : "fragment") + " shader failed\n" + errMsg);
				return {};
			}

			if (preparePackaged || (useCache && !App->checkStartup))
			{
				const QString& targetDir = preparePackaged ? packagedDir : userDir;
				QDir().mkpath(targetDir);
				QSaveFile out(targetDir + fileName);
				const bool saved = out.open(QFile::WriteOnly) && out.write(spv) == spv.size() && out.commit();
				if (!saved && preparePackaged)
				{
					WARNING("Could not write packaged Vulkan shader cache: " + targetDir + fileName);
					return {};
				}
			}

			return spv;
		}
	}

	bool Shader::CompileVulkanSpv(QString vsCode, QString fsCode, BoolType useCache, bool preparePackaged, QByteArray* outVsSpv, QByteArray* outFsSpv)
	{
		vsCode.replace("\r", "");
		fsCode.replace("\r", "");

		QHash<QString, IntType> varyingLocs;
		IntType nextVaryingLoc = 0;
		IntType objIdxLoc = -1;

		auto processStage = [&](QString& code, bool isVertex)
		{
			// 1. Extract preprocessor lines in forward order
			QStringList defineLines, bodyLines;
			for (const QString& line : code.split('\n'))
			{
				if (line.trimmed().startsWith('#'))
					defineLines.append(line);
				else
					bodyLines.append(line);
			}
			code = bodyLines.join('\n');

			QString stageDecls;

			// 2. Fragment outputs
			if (!isVertex)
			{
				if (code.contains("gl_FragColor"))
				{
					stageDecls += "layout(location = 0) out vec4 out_FragColor;\n";
					code.replace(QRegularExpression("\\bgl_FragColor\\b"), "out_FragColor");
					numOutputs = 1;
				}
				else
				{
					while (true)
					{
						QString outNumStr = NumStr(numOutputs);
						QString outData = "gl_FragData[" + outNumStr + "]";
						if (!code.contains(outData))
							break;

						stageDecls += "layout(location = " + outNumStr + ") out vec4 out_FragData" + outNumStr + ";\n";
						code.replace(outData, "out_FragData" + outNumStr);
						numOutputs++;
					}
					if (numOutputs == 0)
					{
						stageDecls += "layout(location = 0) out vec4 out_FragColor;\n";
						numOutputs = 1;
					}
				}
			}

			// 3. _sampleUvRect helper (Vulkan textures and FBOs are row-0-top, no Y flip)
			QString texHelper;
			if (code.contains("texture2D("))
			{
				QString setLod = "";
				if (!isVertex)
				{
					setLod =
						"\tvec2 uvLod = uvRect.xy + uv * uvRect.zw;\n"
						"\tlod = textureQueryLod(s, uvLod).y;\n";
				}
				texHelper =
					"vec4 _sampleUvRect(sampler2D s, vec4 uvRect, bool repeat, vec2 uv)\n"
					"{\n"
					"\tfloat lod = 0.0;\n" +
					setLod +
					"\tif (repeat)\n"
					"\t{\n"
					"\t\tuv.x = (uv.x < -0.0005 || uv.x > 1.0005) ? fract(uv.x) : clamp(uv.x, 0.0, 1.0);\n"
					"\t\tuv.y = (uv.y < -0.0005 || uv.y > 1.0005) ? fract(uv.y) : clamp(uv.y, 0.0, 1.0);\n"
					"\t}\n"
					"\telse\n"
					"\t{\n"
					"\t\tuv = clamp(uv, 0.0, 1.0);\n"
					"\t}\n"
					"\tvec2 texSize = vec2(textureSize(s, 0));\n"
					"\tvec2 eps = min(vec2(0.01) / max(texSize, vec2(1.0)), uvRect.zw * 0.25);\n"
					"\tvec2 atlasUv = clamp(uvRect.xy + uv * uvRect.zw, uvRect.xy + eps, uvRect.xy + uvRect.zw - eps);\n"
					"\treturn textureLod(s, atlasUv, lod);\n"
					"}\n\n";
			}

			// 4. Vertex attributes -> explicit layout locations matching VulkanContext pipeline
			if (isVertex)
			{
				code.replace(QRegularExpression("(?m)^\\s*attribute\\s+\\w+\\s+\\w+\\s*;\\s*$"), "");
				switch (vertexFormat)
				{
					case PRIMITIVE:
						stageDecls +=
							"layout(location = 0) in vec3 in_Position;\n"
							"layout(location = 1) in vec4 in_Colour;\n"
							"layout(location = 2) in vec2 in_TextureCoord;\n";
						break;

					case VERTEX_BUFFER:
						stageDecls +=
							"layout(location = 0) in vec3 in_Position;\n"
							"layout(location = 1) in uint _aNormal;\n"
							"layout(location = 2) in uint _aColor;\n"
							"layout(location = 3) in vec2 in_TextureCoord;\n"
							"layout(location = 4) in uint _aData;\n"
							"layout(location = 5) in uint _aTangent;\n"
							"vec3 in_Normal;\n"
							"vec4 in_Colour;\n"
							"vec4 in_Wave;\n"
							"vec3 in_Tangent;\n";
						break;

					case WORLD:
						stageDecls +=
							"layout(location = 0) in uint in_Pos;\n"
							"layout(location = 1) in uint in_Data;\n";
						break;

					default:
						WARNING("Vulkan shader " + name + ": unknown vertex format");
						break;
				}
				if (useBatching)
					stageDecls += "uint _objIndex;\n";
			}

			// 5. Varyings -> explicit matching layout(location = L)
			static const QRegularExpression varRe("(?m)^\\s*(flat\\s+)?varying\\s+(\\w+)\\s+(\\w+)\\s*;\\s*$");
			QRegularExpressionMatchIterator varIt = varRe.globalMatch(code);
			struct VarMatch { QString full, decl; };
			QVector<VarMatch> varRepls;
			while (varIt.hasNext())
			{
				QRegularExpressionMatch m = varIt.next();
				QString flatMod = !m.captured(1).trimmed().isEmpty() ? "flat " : "";
				QString typeName = m.captured(2);
				QString varName = m.captured(3);
				IntType loc = -1;
				if (isVertex)
				{
					loc = nextVaryingLoc++;
					varyingLocs[varName] = loc;
				}
				else
				{
					if (varyingLocs.contains(varName))
						loc = varyingLocs.value(varName);
					else
					{
						loc = nextVaryingLoc++;
						varyingLocs[varName] = loc;
					}
				}
				QString decl = "layout(location = " + NumStr(loc) + ") " + flatMod + (isVertex ? "out " : "in ") + typeName + " " + varName + ";\n";
				varRepls.append({ m.captured(0), decl });
			}
			for (const VarMatch& vm : varRepls)
			{
				stageDecls += vm.decl;
				code.replace(vm.full, "");
			}

			if (useBatching)
			{
				if (isVertex)
				{
					objIdxLoc = nextVaryingLoc++;
					stageDecls += "layout(location = " + NumStr(objIdxLoc) + ") flat out uint _vObjIndex;\n";
				}
				else
				{
					if (objIdxLoc < 0)
						objIdxLoc = nextVaryingLoc++;
					stageDecls += "layout(location = " + NumStr(objIdxLoc) + ") flat in uint _vObjIndex;\n";
				}
			}

			QString definesBlock = defineLines.isEmpty() ? QString() : (defineLines.join('\n') + "\n\n");
			code = definesBlock + stageDecls + "\n" + texHelper + code;

			// 6. Common uniform/matrix/texture2D translation
			LoadCodeCommon(code);
		};

		processStage(vsCode, true);
		processStage(fsCode, false);

		// Register sampler atlas UV & repeat state uniforms in _StaticUBO
		if (numSamplers > 0)
		{
			AddUniform("_uUvRect", "vec4", true, true, numSamplers);
			AddUniform("_uTexRepeat", "int", true, true, numSamplers);
		}

		// Build _StaticUBO (binding = 0, std430 readonly buffer)
		QString staticUbo = "layout(set = 0, binding = 0, std430) readonly buffer _StaticUBO\n{\n";
		IntType staticMemberCount = 0;
		for (IntType i = 0; i < numUniforms; i++)
		{
			const UniformState& uni = uniforms[i];
			if (!uni.isStatic || uni.type == SAMPLER2D || !uni.bufferSize)
				continue;

			staticUbo += "\tlayout(offset = " + NumStr(uni.bufferOffset) + ") " + uni.typeName + " " + uni.name;
			if (uni.isArray)
				staticUbo += "[" + NumStr(uni.arrayMaxSize) + "]";
			staticUbo += ";\n";
			staticMemberCount++;
		}
		if (staticMemberCount == 0)
			staticUbo += "\tint _mi_unused;\n";
		staticUbo += "};\n\n";

		// Build _BatchSSBO (binding = 1, std430 readonly buffer) if batching enabled
		QString ssboDef;
		if (useBatching)
		{
			if (batchBufferObjectSize <= 0)
			{
				batchBufferObjectSize = 16;
				batchBufferMaxObjects = MAX_BATCH_BUFFER_SIZE / batchBufferObjectSize;
				batchBufferSize = batchBufferMaxObjects * batchBufferObjectSize;
				ssboDef =
					"struct _BatchObj\n{\n\tivec4 _mi_unused_obj;\n};\n\n"
					"layout(set = 0, binding = 1, std430) readonly buffer _BatchSSBO\n{\n\t_BatchObj _obj[" + NumStr(batchBufferMaxObjects) + "];\n};\n\n";
			}
			else
			{
				IntType rawObjSize = batchBufferObjectSize;
				batchBufferObjectSize = (IntType)std::ceil(rawObjSize / 16.0) * 16;
				batchBufferMaxObjects = MAX_BATCH_BUFFER_SIZE / batchBufferObjectSize;
				batchBufferSize = batchBufferMaxObjects * batchBufferObjectSize;

				IntType maxMemberAlign = 4;
				ssboDef = "struct _BatchObj\n{\n";
				for (IntType i = 0; i < numUniforms; i++)
				{
					const UniformState& uni = uniforms[i];
					if (uni.isStatic)
						continue;

					IntType align = 4;
					if (uni.type == VEC2) align = 8;
					else if (uni.type == VEC3 || uni.type == VEC4 || uni.type == MAT4) align = 16;
					maxMemberAlign = std::max(maxMemberAlign, align);

					ssboDef += "\t" + uni.typeName + " " + uni.name + ";\n";

					QRegularExpression uniFind("\\b" + uni.name + "\\b");
					vsCode.replace(uniFind, "_obj[_objIndex]." + uni.name);
					fsCode.replace(uniFind, "_obj[_vObjIndex]." + uni.name);
				}

				// In std430, struct stride only auto-aligns to maxMemberAlign; pad explicitly to 16 bytes
				if (maxMemberAlign < 16 && (rawObjSize % 16) != 0)
				{
					IntType padInts = (16 - (rawObjSize % 16)) / 4;
					for (IntType p = 0; p < padInts; p++)
						ssboDef += "\tint _mi_pad" + NumStr(p) + ";\n";
				}
				ssboDef +=
					"};\n\n"
					"layout(set = 0, binding = 1, std430) readonly buffer _BatchSSBO\n{\n\t_BatchObj _obj[" + NumStr(batchBufferMaxObjects) + "];\n};\n\n";
			}
		}

		// Build sampler bindings (2 .. 2 + numSamplers - 1)
		QString samplerDecls;
		for (IntType i = 0; i < numUniforms; i++)
		{
			const UniformState& uni = uniforms[i];
			if (uni.type != SAMPLER2D)
				continue;

			IntType sIdx = samplerNameMap.value(uni.name, -1);
			if (sIdx < 0)
				continue;
			if (sIdx >= 16)
			{
				WARNING("Shader " + name + ": sampler count exceeds Vulkan binding limit (16)");
				continue;
			}
			samplerDecls += "layout(set = 0, binding = " + NumStr(2 + sIdx) + ") uniform sampler2D " + uni.name + ";\n";
		}
		if (!samplerDecls.isEmpty())
			samplerDecls += "\n";

		// Wrap vertex shader main() to unpack attributes and convert clip space Y/Z for Vulkan
		vsCode.replace(QRegularExpression("\\bvoid\\s+main\\s*\\(\\s*\\)"), "void _mi_main()");
		QString vsWrapper = "\nvoid main()\n{\n";
		if (vertexFormat == VERTEX_BUFFER)
		{
			vsWrapper +=
				"\tin_Normal = " UNPACK_VERTEX_NORMAL("_aNormal") ";\n"
				"\tin_Colour = " UNPACK_VERTEX_COLOR("_aColor") ";\n"
				"\tin_Wave = " UNPACK_VERTEX_WAVE("_aData") ";\n"
				"\tin_Tangent = " UNPACK_VERTEX_NORMAL("_aTangent") ";\n";
		}
		if (useBatching)
		{
			vsWrapper +=
				"\t_objIndex = _aData >> 16u;\n"
				"\t_vObjIndex = _objIndex;\n";
		}
		vsWrapper +=
			"\t_mi_main();\n"
			"\tgl_Position.y = -gl_Position.y;\n"
			"\tgl_Position.z = (gl_Position.z + gl_Position.w) * 0.5;\n"
			"}\n";
		vsCode += vsWrapper;

		QString preamble = "#version 450\n\n" + staticUbo + ssboDef + samplerDecls;
		QString finalVs = preamble + vsCode;
		QString finalFs = preamble + fsCode;

		// Compile GLSL -> SPIR-V (with SHA-256 disk cache)
		QByteArray vsSpv = CompileStageSpv(name, finalVs, true, useCache, preparePackaged);
		QByteArray fsSpv = CompileStageSpv(name, finalFs, false, useCache, preparePackaged);
		if (vsSpv.isEmpty() || fsSpv.isEmpty())
			return false;

		if (outVsSpv) *outVsSpv = vsSpv;
		if (outFsSpv) *outFsSpv = fsSpv;
		return true;
	}

	void Shader::LoadCodeVulkan(QString vsCode, QString fsCode, BoolType useCache)
	{
		if (vkVertModule)
		{
			VulkanContext::DestroyShaderModule(vkVertModule);
			vkVertModule = nullptr;
		}
		if (vkFragModule)
		{
			VulkanContext::DestroyShaderModule(vkFragModule);
			vkFragModule = nullptr;
		}

		QByteArray vsSpv, fsSpv;
		if (!CompileVulkanSpv(vsCode, fsCode, useCache, false, &vsSpv, &fsSpv))
			return;

		void* vsMod = VulkanContext::CreateShaderModule(vsSpv.constData(), (size_t)vsSpv.size());
		void* fsMod = VulkanContext::CreateShaderModule(fsSpv.constData(), (size_t)fsSpv.size());
		if (!vsMod || !fsMod)
		{
			if (vsMod) VulkanContext::DestroyShaderModule(vsMod);
			if (fsMod) VulkanContext::DestroyShaderModule(fsMod);
			WARNING("Shader " + name + ": VkShaderModule creation failed");
			return;
		}
		vkVertModule = vsMod;
		vkFragModule = fsMod;

		// Allocate CPU staging buffers for _StaticUBO and optional _BatchSSBO
		staticBufferSize = std::max<IntType>(256, (IntType)std::ceil(staticBufferSize / 16.0) * 16);
		staticBufferData = new char[staticBufferSize]();
		if (useBatching && batchBufferSize > 0)
			batchBufferData = new char[batchBufferSize]();
	}

	bool Shader::PrepareAllVulkanShaderCache()
	{
		struct ScopedVulkanBackend
		{
			IntType prev;
			ScopedVulkanBackend() : prev(renderer_backend_get_active()) { renderer_backend_set_active(e_gfx_VULKAN); }
			~ScopedVulkanBackend() { renderer_backend_set_active(prev); }
		} scopedVk;

		QString packagedDir = QCoreApplication::applicationDirPath() + "/Data/ShaderCache/Vulkan";
		if (!QDir().mkpath(packagedDir))
		{
			WARNING("Could not create packaged Vulkan shader cache directory: " + packagedDir);
			return false;
		}

		struct ShaderSpec
		{
			QString name;
			VertexFormat format;
			BoolType batching;
		};
		QVector<ShaderSpec> specs;
		QSet<QString> seen;

		auto addSpec = [&](const QString& sName, VertexFormat fmt, BoolType batch)
		{
			QString key = sName + "|" + NumStr((IntType)fmt) + "|" + (batch ? "1" : "0");
			if (seen.contains(key))
				return;
			seen.insert(key);
			specs.append({ sName, fmt, batch });
		};

		if (!allShaders.isEmpty())
		{
			for (const Shader* sh : allShaders)
				if (sh)
					addSpec(sh->name, sh->vertexFormat, sh->useBatching);
		}
		else
		{
			// Headless enumeration of all bundled shaders
			QString shaderDir =
			#if DEBUG_MODE
				QString(ASSETS_DIR "/Shaders");
			#else
				QString(":/Shaders");
			#endif
			QDir dir(shaderDir);
			const QStringList vshFiles = dir.entryList(QStringList() << "*.vsh", QDir::Files, QDir::Name);
			for (const QString& file : vshFiles)
			{
				QString base = file.left(file.size() - 4);
				if (base == "primitive" || base == "world_checker")
					addSpec(base, PRIMITIVE, false);
				else if (base == "world_preview")
					addSpec(base, WORLD, false);
				else if (base == "world_box" || base == "world_box_resize" || base == "world_player")
					addSpec(base, VERTEX_BUFFER, true);
				else
					addSpec(base, UNKNOWN, false);
			}
		}

		// Always ensure World Importer preview shaders are cached too (created lazily on demand)
		addSpec("primitive", PRIMITIVE, false);
		addSpec("world_checker", PRIMITIVE, false);
		addSpec("world_preview", WORLD, false);
		addSpec("world_box", VERTEX_BUFFER, true);
		addSpec("world_box_resize", VERTEX_BUFFER, true);
		addSpec("world_player", VERTEX_BUFFER, true);

		if (specs.isEmpty())
		{
			WARNING("No shaders found for Vulkan SPIR-V cache preparation");
			return false;
		}

		IntType okCount = 0;
		IntType failCount = 0;
		for (const ShaderSpec& spec : specs)
		{
			Shader tmp(VulkanPrepTag{}, spec.name, spec.format, spec.batching);
			QString vsCode, fsCode;
			if (!tmp.ReadShaderSources(vsCode, fsCode))
			{
				WARNING("Vulkan shader cache prep: failed reading sources for " + spec.name);
				failCount++;
				continue;
			}
			if (!tmp.CompileVulkanSpv(vsCode, fsCode, true, true, nullptr, nullptr))
			{
				WARNING("Vulkan shader cache prep failed: " + spec.name);
				failCount++;
				continue;
			}
			okCount++;
		}

		DEBUG("Prepared Vulkan SPIR-V shader cache: " + NumStr(okCount) + "/" + NumStr(specs.size()) + " shaders");
		return failCount == 0 && okCount > 0;
	}
}
