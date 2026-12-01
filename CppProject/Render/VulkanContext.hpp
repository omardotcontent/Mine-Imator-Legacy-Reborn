#pragma once

#include "Common.hpp"
#include "Type/VecType.hpp"
#include "Matrix.hpp"

#include <QColor>
#include <QImage>
#include <QRect>
#include <QSize>
#include <QWidget>
#include <cstdint>

namespace CppProject
{
	struct FrameBuffer;
	struct Shader;
	struct Surface;

	// Opaque Vulkan handles (kept header-clean so vulkan.h / Xlib macros never pollute callers)
	struct VkTexHandle;
	struct VkMeshBuffers
	{
		void* vertexBuffer = nullptr;
		void* vertexMemory = nullptr;
		uint64_t vertexSize = 0;
		void* indexBuffer = nullptr;
		void* indexMemory = nullptr;
		uint64_t indexSize = 0;
	};

	struct VulkanSwapchain
	{
		explicit VulkanSwapchain(QWidget* targetWidget);
		~VulkanSwapchain();

		void MarkDirty();
		void Present(FrameBuffer* srcFbo);

		struct Impl;
		Impl* d = nullptr;
	};

	namespace VulkanContext
	{
		bool Init();
		void Shutdown();
		bool IsReady();
		uintptr_t GetDeviceHandle();
		IntType GetMaxSize();

		// Frame synchronization & deferred cleanup
		void FlushAndWait();

		// Shader module compilation / destruction
		void* CreateShaderModule(const void* spvData, size_t spvBytes);
		void DestroyShaderModule(void* mod);

		// Textures
		IntType CreateTexture(const QImage& img);
		void DestroyTexture(IntType id);
		void GenerateMipmaps(IntType id);

		// Framebuffers (color + optional depth/stencil)
		void CreateFrameBuffer(FrameBuffer* fb, QSize size, bool depthBuffer, bool hdr);
		void DestroyFrameBuffer(FrameBuffer* fb);
		IntType GetFrameBufferColorTexId(const FrameBuffer* fb);
		bool BeginFrameBuffer(FrameBuffer* fb);
		void EndFrameBuffer(FrameBuffer* fb);
		void CopyFrameBufferData(FrameBuffer* fb, bool color, uchar* dst);
		void SetMRTIndex(IntType index, FrameBuffer* fb);
		void ResetMRT();

		// Clears & dynamic scissor/render state
		void ClearColor(QColor color);
		void ClearDepth();
		void SetCulling(bool enabled);
		void SetCullFrontFace(bool enabled);
		void SetDepthTest(bool enabled);
		void SetDepthWrite(bool enabled);
		void SetBlendingFuncs(IntType src, IntType dest, IntType alphasrc, IntType alphadest);
		void SetColorMask(bool enabled);
		void SetStencilMode(int mode); // 0 = off, 1 = write 1, 2 = test == 1
		void ClearStencil();

		// Mesh & dynamic vertex/index streaming
		bool CreateMeshBuffers(VkMeshBuffers& mb, const void* vData, uint64_t vBytes, const void* iData, uint64_t iBytes);
		bool UpdateMeshVertexBuffer(VkMeshBuffers& mb, const void* vData, uint64_t vBytes);
		void DestroyMeshBuffers(VkMeshBuffers& mb);
		void BindStaticBuffers(const VkMeshBuffers& mb);
		void BindDynamicBuffers(const void* vData, uint64_t vBytes, const void* iData, uint64_t iBytes);

		// Draw submission from Shader::SubmitVertices
		void SubmitDraw(
			void* vsModule,
			void* fsModule,
			int vertexFormat,
			int renderMode,
			IntType numIndices,
			const void* staticUniformData,
			uint32_t staticUniformBytes,
			const void* batchUniformData,
			uint32_t batchUniformBytes,
			IntType numSamplers,
			const IntType* samplerTexIds,
			const BoolType* samplerFilters,
			const BoolType* samplerMipMaps,
			IntType lodBias);
	}
}
