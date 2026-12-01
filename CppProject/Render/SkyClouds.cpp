#include "SkyClouds.hpp"
#include <algorithm>

namespace CppProject
{
	static IntType cloudDepth = null_;
	static IntType cloudColor = null_;
	SkyCloudVolParams g_bg_sky_clouds_vol;

	static void SubmitCloudVec4(const StringType& name, RealType x, RealType y, RealType z, RealType w)
	{
		VarType uniform = DsMap(idInt(global::render_shader_obj, uniform_map)).Value(name);
		if (!is_undefined(uniform) && uniform > -IntType(1))
			shader_submit_vec4((IntType)uniform, x, y, z, w);
	}

	void BindSkyCloudVolMediumUniforms(const SkyCloudVolParams& vol)
	{
		auto* app = global::_app;
		RealType evoPhase = (app->background_time / 60.0 + app->background_sky_time * 0.15) * vol.evolution_speed * 0.35;
		SubmitCloudVec4(StringType("uCloudVolShape"),
			(RealType)vol.style, vol.density, vol.coverage, vol.anvil);
		SubmitCloudVec4(StringType("uCloudVolProfile"),
			vol.bottom_softness, vol.top_softness, vol.edge_softness, evoPhase);
		SubmitCloudVec4(StringType("uCloudVolNoise"),
			vol.noise_scale, vol.detail_strength, vol.smooth_texture ? 1.0 : 0.0, 0.0);
	}

	BoolType SkyCloudsVolumetric()
	{
		return global::_app->background_sky_clouds_mode == StringType("volumetric");
	}

	BoolType SkyCloudsVisible()
	{
		return SkyCloudsVolumetric() && global::render_background &&
			global::_app->background_sky_clouds_show > 0 && global::_app->background_sky_clouds_thickness > 0;
	}

	RealType SkyCloudTileSize()
	{
		return max({ 1.0, global::_app->background_sky_clouds_size * 32.0 });
	}

	RealType SkyCloudOffset(RealType tileSize)
	{
		auto* app = global::_app;
		return mod(app->background_sky_clouds_speed * (app->background_time * 0.25 + app->background_sky_time * 100.0) +
			app->background_sky_clouds_offset, tileSize);
	}

	IntType SkyCloudTexture()
	{
		VarType res = global::_app->background_sky_clouds_tex;
		if (!res_is_ready(res))
			res = global::mc_res;
		return idVar(res, type) == e_res_type_PACK ? idVar(res, clouds_texture) : idVar(res, texture);
	}

	void BindSkyCloudTexture(IntType sampler, IntType texture, BoolType linear)
	{
		texture_set_stage(sampler, sprite_get_texture(texture, IntType(0)));
		gpu_set_texfilter_ext(sampler, linear);
		gpu_set_texrepeat_ext(sampler, true);
	}

	void FreeSkyCloudDepth()
	{
		surface_free(cloudDepth);
		cloudDepth = null_;
		surface_free(cloudColor);
		cloudColor = null_;
	}

	void RenderSkyClouds(ScopeAny self, IntType colorSurface, BoolType highQuality, BoolType allowFog)
	{
		if (!SkyCloudsVisible())
			return;
		const SkyCloudVolParams vol = SkyCloudVolEffective();
		IntType cloudTexture = SkyCloudTexture();
		if (vol.style != 1 && !sprite_exists(cloudTexture))
			return;
		if (!sprite_exists(cloudTexture))
			cloudTexture = idVar(global::mc_res, clouds_texture);
		if (!sprite_exists(cloudTexture))
			return;

		extern BoolType g_rendering_planar_mirror;
		RealType effScale = std::clamp((double)vol.resolution_scale, 0.25, 1.0);
		if (!highQuality || g_rendering_planar_mirror)
			effScale = std::min(effScale, 0.5);
		const IntType cloudW = std::max<IntType>(1, (IntType)std::llround((double)global::render_width * (double)effScale));
		const IntType cloudH = std::max<IntType>(1, (IntType)std::llround((double)global::render_height * (double)effScale));
		const BoolType useOffscreen = (cloudW < global::render_width || cloudH < global::render_height);

		// The post-effect G-buffer is clipped at 5000 units. Use scene depth out to the camera's far plane.
		cloudDepth = surface_require(cloudDepth, cloudW, cloudH);
		surface_set_target(cloudDepth);
		gpu_set_blendmode_ext(bm_one, bm_zero);
		draw_clear_alpha(c_white, 0.0);
		render_world_start();
		const MatrixType projectionInv = matrix_inverse(global::proj_matrix);
		const MatrixType viewInv = matrix_inverse(global::view_matrix);
		const RealType nearPlane = global::cam_near;
		const RealType farPlane = global::cam_far;
		render_world(self, e_render_mode_DEPTH_NO_SKY);
		render_world_done();
		surface_reset_target();

		const RealType tileSize = SkyCloudTileSize();
		auto* app = global::_app;
		if (useOffscreen)
		{
			cloudColor = surface_require(cloudColor, cloudW, cloudH);
			surface_set_target(cloudColor);
			gpu_set_blendmode_ext(bm_one, bm_zero);
			draw_clear_alpha(c_black, 0.0);
			render_set_projection_ortho(0, 0, cloudW, cloudH, 0);
		}
		else
		{
			surface_set_target(colorSurface);
			render_set_projection_ortho(0, 0, global::render_width, global::render_height, 0);
			gpu_set_blendmode_ext_sepalpha(bm_one, bm_inv_src_alpha, bm_zero, bm_one);
		}
		global::render_shader_obj = DsMap(global::shader_map).Value(ID_shader_sky_clouds);
		withOne (obj_shader, global::render_shader_obj, noone)
		{
			shader_set(self->shader);
			const IntType depthSampler = DsMap(self->sampler_map).Value(StringType("uDepthBuffer"));
			texture_set_stage(depthSampler, surface_get_texture(cloudDepth));
			gpu_set_texfilter_ext(depthSampler, false);
			gpu_set_texrepeat_ext(depthSampler, false);
			BindSkyCloudTexture(DsMap(self->sampler_map).Value(StringType("uCloudTexture")), cloudTexture, vol.smooth_texture);

			render_set_uniform(StringType("uProjMatrixInv"), projectionInv);
			render_set_uniform(StringType("uViewMatrixInv"), viewInv);
			render_set_uniform_vec2(StringType("uDepthRange"), nearPlane, farPlane);
			render_set_uniform_vec2(StringType("uScreenSize"), cloudW, cloudH);
			render_set_uniform(StringType("uCloudTileSize"), tileSize);
			render_set_uniform(StringType("uCloudOffset"), SkyCloudOffset(tileSize));
			render_set_uniform(StringType("uCloudHeight"), app->background_sky_clouds_height);
			render_set_uniform(StringType("uCloudThickness"), app->background_sky_clouds_thickness);
			BindSkyCloudVolMediumUniforms(vol);
			SubmitCloudVec4(StringType("uCloudVolLight"),
				vol.sun_intensity, vol.silver_lining, vol.silver_spread, vol.ambient);
			SubmitCloudVec4(StringType("uCloudVolLight2"),
				vol.underside_darkness, vol.night_brightness, vol.max_distance, vol.horizon_fade);
			render_set_uniform_color(StringType("uCloudColor"), app->background_sky_clouds_final, 1.0);
			render_set_uniform_color(StringType("uCloudFogColor"), app->background_fog_color_final, 1.0);
			render_set_uniform_vec2(StringType("uCloudFogRange"),
				app->background_fog_distance - max({ 1.0, app->background_fog_size }), app->background_fog_distance);
			render_set_uniform_int(StringType("uCloudFog"), allowFog && app->background_fog_show > 0 && app->background_fog_sky > 0);
			render_set_uniform_int(StringType("uCloudHeightFog"), highQuality && allowFog && app->project_render_height_fog > 0);
			render_set_uniform_vec2(StringType("uCloudHeightFogParams"), app->project_render_height_fog_height, app->project_render_height_fog_density);
			render_set_uniform_color(StringType("uCloudHeightFogColor"), app->project_render_height_fog_color, 1.0);
			render_set_uniform(StringType("uCloudFogScatter"), (highQuality && allowFog) ? (RealType)app->project_render_fog_scatter : 0.0);
			render_set_uniform_color(StringType("uCloudFogScatterColor"), app->project_render_fog_scatter_color, 1.0);
			VecType& sun = app->background_sun_direction;
			render_set_uniform_vec3(StringType("uCloudSunDir"), sun.Real(X_), sun.Real(Y_), sun.Real(Z_));
			render_set_uniform_color(StringType("uCloudSunColor"), app->background_sunlight_color_final, 1.0);
			const int hqRaySteps = std::clamp((int)vol.ray_steps, 12, 96);
			const int previewRaySteps = std::clamp((int)(vol.ray_steps / 3), 12, 32);
			const int hqLightSteps = std::clamp((int)vol.light_steps, 1, 8);
			const int previewLightSteps = std::clamp((int)(vol.light_steps / 2), 1, 3);
			render_set_uniform_int(StringType("uCloudSteps"), highQuality ? hqRaySteps : previewRaySteps);
			render_set_uniform_int(StringType("uCloudLightSteps"), highQuality ? hqLightSteps : previewLightSteps);
			draw_blank(0, 0, cloudW, cloudH);
			shader_clear();
		}
		gpu_set_blendmode(bm_normal);
		surface_reset_target();

		if (useOffscreen)
		{
			surface_set_target(colorSurface);
			render_set_projection_ortho(0, 0, global::render_width, global::render_height, 0);
			gpu_set_blendmode_ext_sepalpha(bm_one, bm_inv_src_alpha, bm_zero, bm_one);
			gpu_set_texfilter(true);
			draw_surface_ext(cloudColor, 0, 0,
				(RealType)global::render_width / (RealType)cloudW,
				(RealType)global::render_height / (RealType)cloudH,
				0.0, c_white, 1.0);
			gpu_set_texfilter(false);
			gpu_set_blendmode(bm_normal);
			surface_reset_target();
		}
	}
}
