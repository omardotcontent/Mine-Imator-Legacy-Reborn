#pragma once

#include "Generated/Scripts.hpp"
#include <cmath>

namespace CppProject
{
	inline constexpr IntType ID_shader_sky_clouds = 3015;

	struct SkyCloudVolParams
	{
		IntType style = 0;               // 0 = Minecraft Texture, 1 = Procedural 3D
		RealType density = 1.0;          // 0.10 .. 5.0
		RealType coverage = 0.55;        // 0.00 .. 1.00
		RealType bottom_softness = 0.20; // 0.02 .. 0.80
		RealType top_softness = 0.28;    // 0.02 .. 0.80
		RealType anvil = 0.0;            // 0.00 .. 1.00
		RealType noise_scale = 1.0;      // 0.15 .. 5.00
		RealType detail_strength = 0.35; // 0.00 .. 1.00
		RealType edge_softness = 0.30;   // 0.00 .. 1.00
		BoolType smooth_texture = false; // false = blocky/pixel, true = bilinear smooth
		RealType evolution_speed = 0.25; // 0.00 .. 4.00
		RealType sun_intensity = 1.0;    // 0.00 .. 3.00
		RealType silver_lining = 0.50;   // 0.00 .. 3.00
		RealType silver_spread = 0.50;   // 0.05 .. 1.00
		RealType ambient = 1.0;          // 0.00 .. 2.50
		RealType underside_darkness = 0.45; // 0.00 .. 1.00
		RealType night_brightness = 0.35;   // 0.00 .. 2.00
		IntType ray_steps = 48;          // 12 .. 96
		IntType light_steps = 4;         // 1 .. 8
		RealType max_distance = 1.0;     // 0.25 .. 4.00
		RealType horizon_fade = 0.72;    // 0.20 .. 0.98
		RealType resolution_scale = 0.75; // 0.25 .. 1.00

		bool operator==(const SkyCloudVolParams& o) const
		{
			auto eq = [](RealType a, RealType b) { return std::abs((double)a - (double)b) < 1e-6; };
			return style == o.style
				&& eq(density, o.density)
				&& eq(coverage, o.coverage)
				&& eq(bottom_softness, o.bottom_softness)
				&& eq(top_softness, o.top_softness)
				&& eq(anvil, o.anvil)
				&& eq(noise_scale, o.noise_scale)
				&& eq(detail_strength, o.detail_strength)
				&& eq(edge_softness, o.edge_softness)
				&& smooth_texture == o.smooth_texture
				&& eq(evolution_speed, o.evolution_speed)
				&& eq(sun_intensity, o.sun_intensity)
				&& eq(silver_lining, o.silver_lining)
				&& eq(silver_spread, o.silver_spread)
				&& eq(ambient, o.ambient)
				&& eq(underside_darkness, o.underside_darkness)
				&& eq(night_brightness, o.night_brightness)
				&& ray_steps == o.ray_steps
				&& light_steps == o.light_steps
				&& eq(max_distance, o.max_distance)
				&& eq(horizon_fade, o.horizon_fade)
				&& eq(resolution_scale, o.resolution_scale);
		}
		bool operator!=(const SkyCloudVolParams& o) const { return !(*this == o); }
	};

	extern SkyCloudVolParams g_bg_sky_clouds_vol;
	SkyCloudVolParams SkyCloudVolEffective();
	void BindSkyCloudVolMediumUniforms(const SkyCloudVolParams& vol);

	BoolType SkyCloudsVolumetric();
	BoolType SkyCloudsVisible();
	RealType SkyCloudTileSize();
	RealType SkyCloudOffset(RealType tileSize);
	IntType SkyCloudTexture();
	void BindSkyCloudTexture(IntType sampler, IntType texture, BoolType linear);
	void RenderSkyClouds(ScopeAny self, IntType colorSurface, BoolType highQuality, BoolType allowFog = true);
	void FreeSkyCloudDepth();
}
