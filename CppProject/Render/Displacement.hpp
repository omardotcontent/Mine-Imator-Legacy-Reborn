#pragma once

#include "Asset/VertexBuffer.hpp"

namespace CppProject
{
	extern IntType g_project_render_pbr_disp_mode; // 0 = Off, 1 = 3D Voxel, 2 = 3D Smooth, 3 = POM (Shader)
	extern IntType g_project_render_pbr_disp_res;  // 8 .. 512 (max grid resolution per face)
	extern IntType g_project_render_pbr_disp_max_objects; // 1 .. 512 (closest displaced objects)
	extern IntType g_project_render_pbr_disp_max_tris;    // 50 .. 10000 (in K, total 3D triangle budget)
	extern RealType g_project_render_pbr_pom_depth;

	void DisplacementResetRenderState();
	void DisplacementSetDiffuseSprite(IntType spriteId);
	void DisplacementSetNormalSprite(IntType spriteId);
	void DisplacementSetTileGrid(float gx, float gy);
	void DisplacementSetWater(BoolType isWater);
	void DisplacementSetSky(BoolType isSky);
	void DisplacementSetGround(BoolType isGround);
	void DisplacementSetObjectOverride(IntType dispMode, RealType pomDepth, IntType dispRes, IntType faceMask = IntType(63));
	void DisplacementPrepareFrameBudget();
	void DisplacementSetCurrentTimeline(IntType tlId);

	void DisplacementOnVertexBufferDestroyed(IntType vbufId);
	void DisplacementOnSpriteDestroyed(IntType spriteId);
	void DisplacementClearCache();
	void DisplacementEndFrame();

	VertexBuffer* DisplacementResolveBuffer(VertexBuffer* srcBuf);
}
