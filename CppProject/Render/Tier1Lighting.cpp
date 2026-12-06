#include "Tier1Lighting.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace CppProject
{
	Tier1RenderSettings g_tier1_render;
	BoolType g_tier1_skip_water_depth = false;

	namespace
	{
		VarType s_evsmFarSurf = null_;
		VarType s_evsmNearSurf = null_;
		VarType s_evsmTempSurf = null_;
		uint64_t s_evsmFarKey = 0;
		uint64_t s_evsmNearKey = 0;
		BoolType s_evsmFarValid = false;
		BoolType s_evsmNearValid = false;
		IntType s_evsmFarTex = -1;
		IntType s_evsmNearTex = -1;
		RealType s_evsmFarCenter = 0.5;
		RealType s_evsmFarZoom = 3.0;
		RealType s_evsmNearCenter = 0.68;
		RealType s_evsmNearZoom = 4.5;

		VarType s_ssgiSurf = null_;
		VarType s_ssgiTempSurf = null_;
		VarType s_iblOutSurf = null_;
		VarType s_ssgiOutSurf = null_;
		VarType s_albedoSurf = null_;
		VarType s_opaqueDepthSurf = null_;
		VarType s_opaqueNormalSurf = null_;

		BoolType IsTonemapActive()
		{
			auto* app = global::_app;
			if (!app)
				return false;
			VarType tm = app->project_render_tonemapper;
			if (global::render_camera != null_ && global::render_effects > 0 && idVar(global::render_camera, value).Value(e_value_CAM_LIGHT_MANAGEMENT) > 0)
				tm = idVar(global::render_camera, value).Value(e_value_CAM_TONEMAPPER);
			return (tm > IntType(0));
		}

		void SubmitVec4IfPresent(const StringType& name, RealType x, RealType y, RealType z, RealType w)
		{
			VarType u = DsMap(idInt(global::render_shader_obj, uniform_map)).Value(name);
			if (!is_undefined(u) && u > -IntType(1))
				shader_submit_vec4((IntType)u, x, y, z, w);
		}

		uint64_t HashEvsmKey(uint64_t baseKey, IntType size, RealType blur)
		{
			uint64_t h = baseKey ^ 0x9e3779b97f4a7c15ULL;
			h ^= (uint64_t)size;
			h *= 1099511628211ULL;
			double b = (double)blur;
			uint64_t bits = 0;
			std::memcpy(&bits, &b, sizeof(bits));
			h ^= bits;
			h *= 1099511628211ULL;
			return h;
		}
	}

	void Tier1ResetSettings()
	{
		g_tier1_render = Tier1RenderSettings{};
		Tier1InvalidateEvsmCache();
	}

	void Tier1SaveSettingsJson()
	{
		json_save_var_bool(StringType("atmo_sky_enable"), g_tier1_render.atmo_sky_enable);
		json_save_var(StringType("atmo_sky_turbidity"), g_tier1_render.atmo_sky_turbidity);
		json_save_var(StringType("atmo_sky_rayleigh"), g_tier1_render.atmo_sky_rayleigh);
		json_save_var(StringType("atmo_sky_mie"), g_tier1_render.atmo_sky_mie);
		json_save_var(StringType("atmo_sky_exposure"), g_tier1_render.atmo_sky_exposure);
		json_save_var_bool(StringType("atmo_sky_sun_disc"), g_tier1_render.atmo_sky_sun_disc);

		json_save_var_bool(StringType("ibl_enable"), g_tier1_render.ibl_enable);
		json_save_var(StringType("ibl_diffuse_strength"), g_tier1_render.ibl_diffuse_strength);
		json_save_var(StringType("ibl_specular_strength"), g_tier1_render.ibl_specular_strength);
		json_save_var_bool(StringType("ibl_use_skybox"), g_tier1_render.ibl_use_skybox);

		json_save_var_bool(StringType("ssgi_enable"), g_tier1_render.ssgi_enable);
		json_save_var(StringType("ssgi_ratio"), g_tier1_render.ssgi_ratio);
		json_save_var(StringType("ssgi_samples"), g_tier1_render.ssgi_samples);
		json_save_var(StringType("ssgi_steps"), g_tier1_render.ssgi_steps);
		json_save_var(StringType("ssgi_radius"), g_tier1_render.ssgi_radius);
		json_save_var(StringType("ssgi_strength"), g_tier1_render.ssgi_strength);

		json_save_var_bool(StringType("evsm_enable"), g_tier1_render.evsm_enable);
		json_save_var(StringType("evsm_blur"), g_tier1_render.evsm_blur);
		json_save_var(StringType("evsm_bleed_reduction"), g_tier1_render.evsm_bleed_reduction);

		json_save_var_bool(StringType("gtao_enable"), g_tier1_render.gtao_enable);
		json_save_var(StringType("ao_multibounce"), g_tier1_render.ao_multibounce);

		json_save_var_bool(StringType("refraction_enable"), g_tier1_render.refraction_enable);
		json_save_var(StringType("refraction_strength"), g_tier1_render.refraction_strength);
		json_save_var(StringType("refraction_dispersion"), g_tier1_render.refraction_dispersion);
		json_save_var_bool(StringType("caustics_enable"), g_tier1_render.caustics_enable);
		json_save_var(StringType("caustics_strength"), g_tier1_render.caustics_strength);
		json_save_var(StringType("caustics_scale"), g_tier1_render.caustics_scale);
	}

	void Tier1LoadSettingsJson(VarType map)
	{
		g_tier1_render.atmo_sky_enable = (value_get_real(DsMap(map).Value(StringType("atmo_sky_enable")), g_tier1_render.atmo_sky_enable) > 0);
		g_tier1_render.atmo_sky_turbidity = clamp(value_get_real(DsMap(map).Value(StringType("atmo_sky_turbidity")), g_tier1_render.atmo_sky_turbidity), 0.5, 4.0);
		g_tier1_render.atmo_sky_rayleigh = clamp(value_get_real(DsMap(map).Value(StringType("atmo_sky_rayleigh")), g_tier1_render.atmo_sky_rayleigh), 0.0, 3.0);
		g_tier1_render.atmo_sky_mie = clamp(value_get_real(DsMap(map).Value(StringType("atmo_sky_mie")), g_tier1_render.atmo_sky_mie), 0.0, 3.0);
		g_tier1_render.atmo_sky_exposure = clamp(value_get_real(DsMap(map).Value(StringType("atmo_sky_exposure")), g_tier1_render.atmo_sky_exposure), 0.25, 3.0);
		g_tier1_render.atmo_sky_sun_disc = (value_get_real(DsMap(map).Value(StringType("atmo_sky_sun_disc")), g_tier1_render.atmo_sky_sun_disc) > 0);

		g_tier1_render.ibl_enable = (value_get_real(DsMap(map).Value(StringType("ibl_enable")), g_tier1_render.ibl_enable) > 0);
		g_tier1_render.ibl_diffuse_strength = clamp(value_get_real(DsMap(map).Value(StringType("ibl_diffuse_strength")), g_tier1_render.ibl_diffuse_strength), 0.0, 2.0);
		g_tier1_render.ibl_specular_strength = clamp(value_get_real(DsMap(map).Value(StringType("ibl_specular_strength")), g_tier1_render.ibl_specular_strength), 0.0, 2.0);
		g_tier1_render.ibl_use_skybox = (value_get_real(DsMap(map).Value(StringType("ibl_use_skybox")), g_tier1_render.ibl_use_skybox) > 0);

		g_tier1_render.ssgi_enable = (value_get_real(DsMap(map).Value(StringType("ssgi_enable")), g_tier1_render.ssgi_enable) > 0);
		g_tier1_render.ssgi_ratio = clamp(value_get_real(DsMap(map).Value(StringType("ssgi_ratio")), g_tier1_render.ssgi_ratio), 0.5, 1.0);
		g_tier1_render.ssgi_samples = (IntType)clamp((IntType)round((RealType)value_get_real(DsMap(map).Value(StringType("ssgi_samples")), g_tier1_render.ssgi_samples)), IntType(4), IntType(24));
		g_tier1_render.ssgi_steps = (IntType)clamp((IntType)round((RealType)value_get_real(DsMap(map).Value(StringType("ssgi_steps")), g_tier1_render.ssgi_steps)), IntType(4), IntType(24));
		g_tier1_render.ssgi_radius = clamp(value_get_real(DsMap(map).Value(StringType("ssgi_radius")), g_tier1_render.ssgi_radius), 4.0, 120.0);
		g_tier1_render.ssgi_strength = clamp(value_get_real(DsMap(map).Value(StringType("ssgi_strength")), g_tier1_render.ssgi_strength), 0.0, 3.0);

		g_tier1_render.evsm_enable = (value_get_real(DsMap(map).Value(StringType("evsm_enable")), g_tier1_render.evsm_enable) > 0);
		g_tier1_render.evsm_blur = clamp(value_get_real(DsMap(map).Value(StringType("evsm_blur")), g_tier1_render.evsm_blur), 0.5, 6.0);
		g_tier1_render.evsm_bleed_reduction = clamp(value_get_real(DsMap(map).Value(StringType("evsm_bleed_reduction")), g_tier1_render.evsm_bleed_reduction), 0.0, 0.8);

		g_tier1_render.gtao_enable = (value_get_real(DsMap(map).Value(StringType("gtao_enable")), g_tier1_render.gtao_enable) > 0);
		g_tier1_render.ao_multibounce = clamp(value_get_real(DsMap(map).Value(StringType("ao_multibounce")), g_tier1_render.ao_multibounce), 0.0, 1.0);

		g_tier1_render.refraction_enable = (value_get_real(DsMap(map).Value(StringType("refraction_enable")), g_tier1_render.refraction_enable) > 0);
		g_tier1_render.refraction_strength = clamp(value_get_real(DsMap(map).Value(StringType("refraction_strength")), g_tier1_render.refraction_strength), 0.0, 2.0);
		g_tier1_render.refraction_dispersion = clamp(value_get_real(DsMap(map).Value(StringType("refraction_dispersion")), g_tier1_render.refraction_dispersion), 0.0, 1.0);
		g_tier1_render.caustics_enable = (value_get_real(DsMap(map).Value(StringType("caustics_enable")), g_tier1_render.caustics_enable) > 0);
		g_tier1_render.caustics_strength = clamp(value_get_real(DsMap(map).Value(StringType("caustics_strength")), g_tier1_render.caustics_strength), 0.0, 2.0);
		g_tier1_render.caustics_scale = clamp(value_get_real(DsMap(map).Value(StringType("caustics_scale")), g_tier1_render.caustics_scale), 0.25, 4.0);

		Tier1InvalidateEvsmCache();
	}

	void Tier1InitShaders()
	{
		// Add new uniforms/samplers to existing sun shadow and SSAO shaders
		withOne (obj_shader, DsMap(global::shader_map).Value(ID_shader_high_light_sun), noone)
		{
			new_shader_sampler(self, StringType("uEvsmBuffer"));
			new_shader_sampler(self, StringType("uEvsmBufferNear"));
			new_shader_uniform(self, StringType("uEvsmEnable"));
			new_shader_uniform(self, StringType("uEvsmBleedReduction"));
			new_shader_uniform(self, StringType("uEvsmSlabParams"));
		}

		withOne (obj_shader, DsMap(global::shader_map).Value(ID_shader_high_ssao), noone)
		{
			new_shader_uniform(self, StringType("uGtaoEnable"));
			new_shader_uniform(self, StringType("uAoMultiBounce"));
		}

		// Atmospheric Sky shader
		withOne (obj_shader, DsMap(global::shader_map).Value(ID_shader_high_atmo_sky), noone)
		{
			for (const char* u : {
				"uProjMatrixInv", "uViewMatrixInv", "uSunDir",
				"uSkyColor", "uHorizonColor", "uGroundColor",
				"uAtmoParams", "uDrawSunDisc", "uTonemapActive",
				"uFogShow", "uFogColor", "uFogParams", "uFogScatterColor",
				"uHeightFogEnable", "uHeightFogParams", "uHeightFogColor"
			})
				new_shader_uniform(self, StringType(u));
		}

		// IBL shader
		withOne (obj_shader, DsMap(global::shader_map).Value(ID_shader_high_ibl), noone)
		{
			for (const char* s : {
				"uDepthBuffer", "uNormalBuffer", "uMaterialBuffer", "uAlbedoBuffer", "uSsaoBuffer", "uEnvTexture"
			})
				new_shader_sampler(self, StringType(s));

			for (const char* u : {
				"uNear", "uFar", "uProjMatrixInv", "uViewMatrixInv",
				"uSunDir", "uSkyColor", "uHorizonColor", "uGroundColor",
				"uAtmoParams", "uIblParams", "uUseAtmoSky", "uUseEnvTex",
				"uHasSsao", "uTonemapActive", "uEnvRotation"
			})
				new_shader_uniform(self, StringType(u));
		}

		// SSGI shader
		withOne (obj_shader, DsMap(global::shader_map).Value(ID_shader_high_ssgi), noone)
		{
			for (const char* s : { "uDepthBuffer", "uNormalBuffer", "uMaterialBuffer" })
				new_shader_sampler(self, StringType(s));

			for (const char* u : {
				"uScreenSize", "uNear", "uFar", "uProjMatrix", "uProjMatrixInv",
				"uRays", "uSteps", "uRadius", "uStrength", "uThickness"
			})
				new_shader_uniform(self, StringType(u));
		}

		// SSGI Albedo-Modulated Composite shader
		withOne (obj_shader, DsMap(global::shader_map).Value(ID_shader_high_ssgi_apply), noone)
		{
			for (const char* s : { "uGiBuffer", "uAlbedoBuffer", "uDepthBuffer", "uMaterialBuffer" })
				new_shader_sampler(self, StringType(s));
		}

		// EVSM conversion + Gaussian blur shader
		withOne (obj_shader, DsMap(global::shader_map).Value(ID_shader_high_evsm_blur), noone)
		{
			new_shader_uniform(self, StringType("uTexelStep"));
			new_shader_uniform(self, StringType("uEvsmSlab"));
			new_shader_uniform(self, StringType("uConvertDepth"));
		}

		// Water Refraction + Sun Caustics shader
		withOne (obj_shader, DsMap(global::shader_map).Value(ID_shader_high_refraction), noone)
		{
			for (const char* s : { "uDepthBuffer", "uNormalBuffer", "uMaterialBuffer", "uOpaqueDepthBuffer", "uOpaqueNormalBuffer" })
				new_shader_sampler(self, StringType(s));

			for (const char* u : {
				"uScreenSize", "uNear", "uFar", "uProjMatrixInv", "uViewMatrixInv",
				"uRefractEnable", "uRefractStrength", "uRefractDispersion",
				"uCausticsEnable", "uCausticsStrength", "uCausticsScale",
				"uHasOpaqueDepth", "uTime", "uSunDir", "uSunColor"
			})
				new_shader_uniform(self, StringType(u));
		}
	}

	void Tier1InvalidateEvsmCache()
	{
		s_evsmFarValid = false;
		s_evsmNearValid = false;
		s_evsmFarKey = 0;
		s_evsmNearKey = 0;
	}

	void Tier1FreeSurfaces()
	{
		if (surface_exists((IntType)s_evsmFarSurf)) surface_free((IntType)s_evsmFarSurf);
		if (surface_exists((IntType)s_evsmNearSurf)) surface_free((IntType)s_evsmNearSurf);
		if (surface_exists((IntType)s_evsmTempSurf)) surface_free((IntType)s_evsmTempSurf);
		if (surface_exists((IntType)s_ssgiSurf)) surface_free((IntType)s_ssgiSurf);
		if (surface_exists((IntType)s_ssgiTempSurf)) surface_free((IntType)s_ssgiTempSurf);
		if (surface_exists((IntType)s_iblOutSurf)) surface_free((IntType)s_iblOutSurf);
		if (surface_exists((IntType)s_ssgiOutSurf)) surface_free((IntType)s_ssgiOutSurf);
		if (surface_exists((IntType)s_albedoSurf)) surface_free((IntType)s_albedoSurf);
		if (surface_exists((IntType)s_opaqueDepthSurf)) surface_free((IntType)s_opaqueDepthSurf);
		if (surface_exists((IntType)s_opaqueNormalSurf)) surface_free((IntType)s_opaqueNormalSurf);
		s_evsmFarSurf = null_;
		s_evsmNearSurf = null_;
		s_evsmTempSurf = null_;
		s_ssgiSurf = null_;
		s_ssgiTempSurf = null_;
		s_iblOutSurf = null_;
		s_ssgiOutSurf = null_;
		s_albedoSurf = null_;
		s_opaqueDepthSurf = null_;
		s_opaqueNormalSurf = null_;
		s_evsmFarTex = -1;
		s_evsmNearTex = -1;
		Tier1InvalidateEvsmCache();
	}

	BoolType Tier1NeedsGBuffer()
	{
		return g_tier1_render.ibl_enable || g_tier1_render.ssgi_enable ||
			g_tier1_render.refraction_enable || g_tier1_render.caustics_enable;
	}

	BoolType Tier1HasRefractionOrCaustics()
	{
		return g_tier1_render.refraction_enable || g_tier1_render.caustics_enable;
	}

	void Tier1CaptureSceneAlbedo(VarType srcSurf)
	{
		if ((!g_tier1_render.ibl_enable && !g_tier1_render.ssgi_enable) || !surface_exists((IntType)srcSurf))
			return;
		const IntType rw = max({ IntType(1), (IntType)global::render_width });
		const IntType rh = max({ IntType(1), (IntType)global::render_height });
		s_albedoSurf = surface_require(s_albedoSurf, rw, rh, false, false);
		surface_set_target((IntType)s_albedoSurf);
		{
			render_set_projection_ortho(IntType(0), IntType(0), rw, rh, IntType(0));
			gpu_set_ztestenable(false);
			gpu_set_zwriteenable(false);
			render_set_culling(false);
			gpu_set_blendmode_ext(bm_one, bm_zero);
			gpu_set_texfilter(false);
			draw_surface_exists(srcSurf, IntType(0), IntType(0));
			gpu_set_blendmode(bm_normal);
			gpu_set_zwriteenable(true);
			gpu_set_ztestenable(true);
		}
		surface_reset_target();
	}

	void Tier1RenderOpaqueGBuffer(ScopeAny self, VarType gw, VarType gh)
	{
		if (!g_tier1_render.caustics_enable)
			return;
		s_opaqueDepthSurf = surface_require(s_opaqueDepthSurf, gw, gh);
		s_opaqueNormalSurf = surface_require(s_opaqueNormalSurf, gw, gh);
		surface_set_target_ext(IntType(0), (IntType)s_opaqueDepthSurf);
		surface_set_target_ext(IntType(1), (IntType)s_opaqueNormalSurf);
		surface_set_target_ext(IntType(2), (IntType)global::render_surface_gbuf_mat);
		{
			gpu_set_blendmode_ext(bm_one, bm_zero);
			draw_clear_alpha(c_white, 0.0);
			g_tier1_skip_water_depth = true;
			render_world_start(global::depth_far);
			render_world(self, e_render_mode_HIGH_SSAO_DEPTH_NORMAL);
			render_world_done();
			g_tier1_skip_water_depth = false;
			gpu_set_blendmode(bm_normal);
		}
		surface_reset_target();
	}

	void Tier1RenderAtmoSky(ScopeAny self)
	{
		if (!g_tier1_render.atmo_sky_enable || !global::render_background)
			return;
		auto* app = global::_app;
		if (!app)
			return;
		// Respect custom skybox image when user enabled one
		if (app->background_image_show > 0 && app->background_image != null_)
			return;

		const MatrixType projInv = matrix_inverse(global::proj_matrix);
		const MatrixType viewInv = matrix_inverse(global::view_matrix);
		const IntType rw = max({ IntType(1), (IntType)global::render_width });
		const IntType rh = max({ IntType(1), (IntType)global::render_height });

		gpu_set_ztestenable(false);
		gpu_set_zwriteenable(false);
		render_set_culling(false);
		gpu_set_blendmode_ext(bm_one, bm_zero);
		render_set_projection_ortho(IntType(0), IntType(0), rw, rh, IntType(0));

		global::render_shader_obj = DsMap(global::shader_map).Value(ID_shader_high_atmo_sky);
		withOne (obj_shader, global::render_shader_obj, noone)
		{
			shader_set(self->shader);
			render_set_uniform(StringType("uProjMatrixInv"), projInv);
			render_set_uniform(StringType("uViewMatrixInv"), viewInv);
			VecType& sun = app->background_sun_direction;
			render_set_uniform_vec3(StringType("uSunDir"), sun.Real(X_), sun.Real(Y_), sun.Real(Z_));
			render_set_uniform_color(StringType("uSkyColor"), app->background_sky_color_final, IntType(1));
			render_set_uniform_color(StringType("uHorizonColor"), app->background_fog_color_final, IntType(1));
			render_set_uniform_color(StringType("uGroundColor"), app->project_render_hemi_ground_color, IntType(1));
			SubmitVec4IfPresent(StringType("uAtmoParams"),
				g_tier1_render.atmo_sky_turbidity,
				g_tier1_render.atmo_sky_rayleigh,
				g_tier1_render.atmo_sky_mie,
				g_tier1_render.atmo_sky_exposure);
			render_set_uniform_int(StringType("uDrawSunDisc"), g_tier1_render.atmo_sky_sun_disc ? IntType(1) : IntType(0));
			render_set_uniform_int(StringType("uTonemapActive"), IsTonemapActive() ? IntType(1) : IntType(0));

			// Support vanilla sky fog & low-lying height mist on atmospheric sky
			const BoolType skyFogOn = (app->background_fog_show > 0 && app->background_fog_sky > 0);
			const RealType fogScaleMath = (((RealType)app->background_fog_height / 1000.0) +
				(((RealType)app->background_fog_height / 1000.0) * max({ app->background_sunrise_alpha, app->background_sunset_alpha })));
			render_set_uniform_int(StringType("uFogShow"), skyFogOn ? IntType(1) : IntType(0));
			render_set_uniform_color(StringType("uFogColor"), app->background_fog_color_final, IntType(1));
			SubmitVec4IfPresent(StringType("uFogParams"),
				fogScaleMath,
				app->project_render_fog_scatter,
				global::cam_from.Real(Z_),
				global::cam_far);
			render_set_uniform_color(StringType("uFogScatterColor"), app->project_render_fog_scatter_color, IntType(1));
			render_set_uniform_int(StringType("uHeightFogEnable"), (app->project_render_height_fog > 0) ? IntType(1) : IntType(0));
			SubmitVec4IfPresent(StringType("uHeightFogParams"),
				app->project_render_height_fog_height,
				app->project_render_height_fog_density,
				0.0,
				0.0);
			render_set_uniform_color(StringType("uHeightFogColor"), app->project_render_height_fog_color, IntType(1));
		}
		draw_blank(IntType(0), IntType(0), rw, rh);
		withOne (obj_shader, global::render_shader_obj, noone)
			shader_clear();

		gpu_set_blendmode(bm_normal);
		gpu_set_zwriteenable(true);
		gpu_set_ztestenable(true);
	}

	void Tier1UpdateSunEvsm(VarType depthSurf, BoolType isNear, uint64_t shadowKey, RealType dCenter, RealType zoomScale)
	{
		if (!g_tier1_render.evsm_enable || !surface_exists((IntType)depthSurf))
			return;

		const RealType clampedCenter = clamp(dCenter, 0.08, 0.92);
		const RealType clampedZoom = clamp(zoomScale, 2.0, 6.0);
		if (isNear)
		{
			s_evsmNearCenter = clampedCenter;
			s_evsmNearZoom = clampedZoom;
		}
		else
		{
			s_evsmFarCenter = clampedCenter;
			s_evsmFarZoom = clampedZoom;
		}

		const IntType srcW = surface_get_width((IntType)depthSurf);
		// Cap EVSM moment map at 2048 so 8K/16K shadow maps still filter at high FPS
		const IntType evsmW = std::clamp<IntType>(srcW, IntType(256), IntType(2048));
		const RealType blurStep = clamp(g_tier1_render.evsm_blur, 0.5, 6.0);
		const uint64_t key = HashEvsmKey(shadowKey ^ (uint64_t)std::llround((double)clampedCenter * 10000.0), evsmW, blurStep);

		VarType& dstSurf = isNear ? s_evsmNearSurf : s_evsmFarSurf;
		uint64_t& cachedKey = isNear ? s_evsmNearKey : s_evsmFarKey;
		BoolType& cachedValid = isNear ? s_evsmNearValid : s_evsmFarValid;
		IntType& cachedTex = isNear ? s_evsmNearTex : s_evsmFarTex;

		extern BoolType g_project_render_shadows_cache;
		const BoolType texOk = (cachedTex >= IntType(0) &&
			surface_exists((IntType)dstSurf) &&
			surface_get_width((IntType)dstSurf) == evsmW &&
			surface_get_texture((IntType)dstSurf) == cachedTex);

		if (g_project_render_shadows_cache && cachedValid && cachedKey == key && texOk)
			return;

		// Allocate HDR RGBA16F moment surfaces (no depth buffer needed)
		dstSurf = surface_require(dstSurf, evsmW, evsmW, false, true);
		s_evsmTempSurf = surface_require(s_evsmTempSurf, evsmW, evsmW, false, true);

		const RealType invSrcW = blurStep / max({ 1.0, (RealType)evsmW });
		const RealType scaleX = (RealType)evsmW / max({ 1.0, (RealType)srcW });

		gpu_set_ztestenable(false);
		gpu_set_zwriteenable(false);
		render_set_culling(false);
		gpu_set_texrepeat(false);
		gpu_set_blendmode_ext(bm_one, bm_zero);

		global::render_shader_obj = DsMap(global::shader_map).Value(ID_shader_high_evsm_blur);
		withOne (obj_shader, global::render_shader_obj, noone)
			shader_set(self->shader);

		// Pass 1: Unpack 24-bit depth -> warp to slab-centered EVSM-4 moments + Horizontal Gaussian blur
		gpu_set_texfilter(false); // Never bilinear-filter packed RGB24 depth!
		surface_set_target((IntType)s_evsmTempSurf);
		{
			render_set_projection_ortho(IntType(0), IntType(0), evsmW, evsmW, IntType(0));
			withOne (obj_shader, global::render_shader_obj, noone)
			{
				render_set_uniform_vec2(StringType("uTexelStep"), invSrcW, 0.0);
				render_set_uniform_vec2(StringType("uEvsmSlab"), clampedCenter, clampedZoom);
				render_set_uniform_int(StringType("uConvertDepth"), IntType(1));
			}
			draw_surface_ext((IntType)depthSurf, IntType(0), IntType(0), scaleX, scaleX, 0.0, c_white, 1.0);
		}
		surface_reset_target();

		// Pass 2: Vertical Gaussian blur on float moments
		gpu_set_texfilter(true);
		surface_set_target((IntType)dstSurf);
		{
			render_set_projection_ortho(IntType(0), IntType(0), evsmW, evsmW, IntType(0));
			withOne (obj_shader, global::render_shader_obj, noone)
			{
				render_set_uniform_vec2(StringType("uTexelStep"), 0.0, invSrcW);
				render_set_uniform_vec2(StringType("uEvsmSlab"), clampedCenter, clampedZoom);
				render_set_uniform_int(StringType("uConvertDepth"), IntType(0));
			}
			draw_surface_exists(s_evsmTempSurf, IntType(0), IntType(0));
		}
		surface_reset_target();

		withOne (obj_shader, global::render_shader_obj, noone)
			shader_clear();

		gpu_set_texfilter(false);
		gpu_set_texrepeat(true);
		gpu_set_blendmode(bm_normal);
		gpu_set_zwriteenable(true);
		gpu_set_ztestenable(true);

		cachedTex = surface_get_texture((IntType)dstSurf);
		cachedKey = key;
		cachedValid = g_project_render_shadows_cache;
	}

	void Tier1BindSunEvsmUniforms(ScopeAny self)
	{
		const BoolType useEvsm = g_tier1_render.evsm_enable && surface_exists((IntType)s_evsmFarSurf);
		render_set_uniform_int(StringType("uEvsmEnable"), useEvsm ? IntType(1) : IntType(0));
		render_set_uniform(StringType("uEvsmBleedReduction"), g_tier1_render.evsm_bleed_reduction);
		SubmitVec4IfPresent(StringType("uEvsmSlabParams"), s_evsmFarCenter, s_evsmFarZoom, s_evsmNearCenter, s_evsmNearZoom);

		VarType evsmFarS = DsMap(sInt(sampler_map)).Value(StringType("uEvsmBuffer"));
		if (!is_undefined(evsmFarS) && evsmFarS > -IntType(1))
		{
			VarType boundSurf = useEvsm ? s_evsmFarSurf : global::render_surface_sun_buffer;
			texture_set_stage((IntType)evsmFarS, surface_get_texture((IntType)boundSurf));
			gpu_set_texfilter_ext((IntType)evsmFarS, useEvsm);
			gpu_set_texrepeat_ext((IntType)evsmFarS, false);
		}

		VarType evsmNearS = DsMap(sInt(sampler_map)).Value(StringType("uEvsmBufferNear"));
		if (!is_undefined(evsmNearS) && evsmNearS > -IntType(1))
		{
			const BoolType hasNearEvsm = useEvsm && surface_exists((IntType)s_evsmNearSurf);
			VarType boundSurf = hasNearEvsm ? s_evsmNearSurf : (useEvsm ? s_evsmFarSurf : global::render_surface_sun_buffer);
			texture_set_stage((IntType)evsmNearS, surface_get_texture((IntType)boundSurf));
			gpu_set_texfilter_ext((IntType)evsmNearS, useEvsm);
			gpu_set_texrepeat_ext((IntType)evsmNearS, false);
		}
	}

	void Tier1BindSsaoGtaoUniforms(ScopeAny self)
	{
		render_set_uniform_int(StringType("uGtaoEnable"), g_tier1_render.gtao_enable ? IntType(1) : IntType(0));
		render_set_uniform(StringType("uAoMultiBounce"), g_tier1_render.ao_multibounce);
	}

	void Tier1BindSsrAtmoUniforms(ScopeAny self)
	{
		(void)self;
		auto* app = global::_app;
		if (!app)
			return;
		BoolType useAtmo = (g_tier1_render.atmo_sky_enable && global::render_background &&
			!(app->background_image_show > 0 && app->background_image != null_));
		render_set_uniform_color(StringType("uGroundColor"), app->project_render_hemi_ground_color, IntType(1));
		SubmitVec4IfPresent(StringType("uAtmoParams"),
			g_tier1_render.atmo_sky_turbidity,
			g_tier1_render.atmo_sky_rayleigh,
			g_tier1_render.atmo_sky_mie,
			g_tier1_render.atmo_sky_exposure);
		render_set_uniform_int(StringType("uUseAtmoSky"), useAtmo ? IntType(1) : IntType(0));
		render_set_uniform_int(StringType("uTonemapActive"), IsTonemapActive() ? IntType(1) : IntType(0));
	}

	VarType Tier1RenderIbl(ScopeAny self, VarType prevsurf, VarType ssaosurf)
	{
		if (!g_tier1_render.ibl_enable)
			return prevsurf;
		if (!surface_exists((IntType)global::render_surface_gbuf_depth) ||
			!surface_exists((IntType)global::render_surface_gbuf_normal) ||
			!surface_exists((IntType)global::render_surface_gbuf_mat))
			return prevsurf;

		auto* app = global::_app;
		if (!app)
			return prevsurf;

		const BoolType hasSsao = (global::render_ssao > 0 && surface_exists((IntType)ssaosurf));
		IntType envSprite = null_;
		BoolType useEnvTex = false;
		if (g_tier1_render.ibl_use_skybox && app->background_image_show > 0 && app->background_image != null_)
		{
			VarType texVar = idVar(app->background_image, texture);
			if (sprite_exists(texVar))
			{
				envSprite = (IntType)texVar;
				useEnvTex = true;
			}
		}

		// Use a dedicated HDR surface (never touch render_surface_post before render_refresh_effects!)
		const IntType rw = max({ IntType(1), (IntType)global::render_width });
		const IntType rh = max({ IntType(1), (IntType)global::render_height });
		s_iblOutSurf = surface_require(s_iblOutSurf, rw, rh, false, true);
		VarType resultsurf = s_iblOutSurf;
		const MatrixType projInv = matrix_inverse(global::render_gbuf_proj_matrix);
		const MatrixType viewInv = matrix_inverse(global::render_gbuf_view_matrix);

		surface_set_target((IntType)resultsurf);
		{
			draw_clear_alpha(c_black, 0.0);
			render_set_projection_ortho(IntType(0), IntType(0), rw, rh, IntType(0));
			gpu_set_ztestenable(false);
			gpu_set_zwriteenable(false);
			render_set_culling(false);
			gpu_set_blendmode_ext(bm_one, bm_zero);
			gpu_set_texrepeat(false);
			gpu_set_texfilter(false);

			global::render_shader_obj = DsMap(global::shader_map).Value(ID_shader_high_ibl);
			withOne (obj_shader, global::render_shader_obj, noone)
			{
				shader_set(self->shader);
				const IntType sDepth = (IntType)DsMap(self->sampler_map).Value(StringType("uDepthBuffer"));
				const IntType sNorm = (IntType)DsMap(self->sampler_map).Value(StringType("uNormalBuffer"));
				const IntType sMat = (IntType)DsMap(self->sampler_map).Value(StringType("uMaterialBuffer"));
				const IntType sAlbedo = (IntType)DsMap(self->sampler_map).Value(StringType("uAlbedoBuffer"));
				const IntType sSsao = (IntType)DsMap(self->sampler_map).Value(StringType("uSsaoBuffer"));
				const IntType sEnv = (IntType)DsMap(self->sampler_map).Value(StringType("uEnvTexture"));

				VarType albedoSurf = surface_exists((IntType)s_albedoSurf) ? s_albedoSurf : prevsurf;
				texture_set_stage(sDepth, surface_get_texture((IntType)global::render_surface_gbuf_depth));
				texture_set_stage(sNorm, surface_get_texture((IntType)global::render_surface_gbuf_normal));
				texture_set_stage(sMat, surface_get_texture((IntType)global::render_surface_gbuf_mat));
				texture_set_stage(sAlbedo, surface_get_texture((IntType)albedoSurf));
				texture_set_stage(sSsao, surface_get_texture((IntType)(hasSsao ? ssaosurf : global::render_surface_gbuf_mat)));
				if (useEnvTex)
					texture_set_stage(sEnv, sprite_get_texture(envSprite, IntType(0)));
				else
					texture_set_stage(sEnv, surface_get_texture((IntType)global::render_surface_gbuf_mat));

				gpu_set_texfilter_ext(sDepth, false);
				gpu_set_texfilter_ext(sNorm, false);
				gpu_set_texfilter_ext(sMat, false);
				gpu_set_texfilter_ext(sAlbedo, false);
				gpu_set_texfilter_ext(sSsao, true);
				gpu_set_texfilter_ext(sEnv, true);

				gpu_set_texrepeat_ext(sDepth, false);
				gpu_set_texrepeat_ext(sNorm, false);
				gpu_set_texrepeat_ext(sMat, false);
				gpu_set_texrepeat_ext(sAlbedo, false);
				gpu_set_texrepeat_ext(sSsao, false);
				gpu_set_texrepeat_ext(sEnv, true);

				render_set_uniform(StringType("uNear"), global::render_gbuf_near);
				render_set_uniform(StringType("uFar"), global::render_gbuf_far);
				render_set_uniform(StringType("uProjMatrixInv"), projInv);
				render_set_uniform(StringType("uViewMatrixInv"), viewInv);

				VecType& sun = app->background_sun_direction;
				render_set_uniform_vec3(StringType("uSunDir"), sun.Real(X_), sun.Real(Y_), sun.Real(Z_));
				render_set_uniform_color(StringType("uSkyColor"), app->background_sky_color_final, IntType(1));
				render_set_uniform_color(StringType("uHorizonColor"), app->background_fog_color_final, IntType(1));
				render_set_uniform_color(StringType("uGroundColor"), app->project_render_hemi_ground_color, IntType(1));

				SubmitVec4IfPresent(StringType("uAtmoParams"),
					g_tier1_render.atmo_sky_turbidity,
					g_tier1_render.atmo_sky_rayleigh,
					g_tier1_render.atmo_sky_mie,
					g_tier1_render.atmo_sky_exposure);
				SubmitVec4IfPresent(StringType("uIblParams"),
					g_tier1_render.ibl_diffuse_strength,
					g_tier1_render.ibl_specular_strength,
					0.0, 0.0);

				render_set_uniform_int(StringType("uUseAtmoSky"), g_tier1_render.atmo_sky_enable ? IntType(1) : IntType(0));
				render_set_uniform_int(StringType("uUseEnvTex"), useEnvTex ? IntType(1) : IntType(0));
				render_set_uniform_int(StringType("uHasSsao"), hasSsao ? IntType(1) : IntType(0));
				render_set_uniform_int(StringType("uTonemapActive"), IsTonemapActive() ? IntType(1) : IntType(0));
				render_set_uniform(StringType("uEnvRotation"), degtorad(app->background_image_rotation));
			}

			draw_surface_exists(prevsurf, IntType(0), IntType(0));

			withOne (obj_shader, global::render_shader_obj, noone)
				shader_clear();
			gpu_set_texrepeat(true);
			gpu_set_blendmode(bm_normal);
			gpu_set_zwriteenable(true);
			gpu_set_ztestenable(true);
		}
		surface_reset_target();
		return resultsurf;
	}

	VarType Tier1RenderSsgi(ScopeAny self, VarType prevsurf)
	{
		if (!g_tier1_render.ssgi_enable || g_tier1_render.ssgi_strength <= 0.001)
			return prevsurf;
		if (!surface_exists((IntType)global::render_surface_gbuf_depth) ||
			!surface_exists((IntType)global::render_surface_gbuf_normal) ||
			!surface_exists((IntType)global::render_surface_gbuf_mat))
			return prevsurf;

		const RealType ratio = clamp(g_tier1_render.ssgi_ratio, 0.5, 1.0);
		const IntType rw = max({ IntType(1), (IntType)global::render_width });
		const IntType rh = max({ IntType(1), (IntType)global::render_height });
		const IntType sw = max({ IntType(2), (IntType)round((RealType)rw * ratio) });
		const IntType sh = max({ IntType(2), (IntType)round((RealType)rh * ratio) });

		s_ssgiSurf = surface_require(s_ssgiSurf, sw, sh, false, true);
		s_ssgiTempSurf = surface_require(s_ssgiTempSurf, sw, sh, false, true);

		const MatrixType projInv = matrix_inverse(global::render_gbuf_proj_matrix);

		// 1. Trace SSGI rays at sw x sh
		gpu_set_ztestenable(false);
		gpu_set_zwriteenable(false);
		render_set_culling(false);
		surface_set_target((IntType)s_ssgiSurf);
		{
			draw_clear_alpha(c_black, 1.0);
			render_set_projection_ortho(IntType(0), IntType(0), sw, sh, IntType(0));
			gpu_set_blendmode_ext(bm_one, bm_zero);
			gpu_set_texrepeat(false);
			gpu_set_texfilter(true);

			global::render_shader_obj = DsMap(global::shader_map).Value(ID_shader_high_ssgi);
			withOne (obj_shader, global::render_shader_obj, noone)
			{
				shader_set(self->shader);
				const IntType sDepth = (IntType)DsMap(self->sampler_map).Value(StringType("uDepthBuffer"));
				const IntType sNorm = (IntType)DsMap(self->sampler_map).Value(StringType("uNormalBuffer"));
				const IntType sMat = (IntType)DsMap(self->sampler_map).Value(StringType("uMaterialBuffer"));

				texture_set_stage(sDepth, surface_get_texture((IntType)global::render_surface_gbuf_depth));
				texture_set_stage(sNorm, surface_get_texture((IntType)global::render_surface_gbuf_normal));
				texture_set_stage(sMat, surface_get_texture((IntType)global::render_surface_gbuf_mat));

				gpu_set_texfilter_ext(sDepth, false);
				gpu_set_texfilter_ext(sNorm, false);
				gpu_set_texfilter_ext(sMat, false);
				gpu_set_texrepeat_ext(sDepth, false);
				gpu_set_texrepeat_ext(sNorm, false);
				gpu_set_texrepeat_ext(sMat, false);

				render_set_uniform_vec2(StringType("uScreenSize"), sw, sh);
				render_set_uniform(StringType("uNear"), global::render_gbuf_near);
				render_set_uniform(StringType("uFar"), global::render_gbuf_far);
				render_set_uniform(StringType("uProjMatrix"), global::render_gbuf_proj_matrix);
				render_set_uniform(StringType("uProjMatrixInv"), projInv);

				render_set_uniform_int(StringType("uRays"), g_tier1_render.ssgi_samples);
				render_set_uniform_int(StringType("uSteps"), g_tier1_render.ssgi_steps);
				render_set_uniform(StringType("uRadius"), g_tier1_render.ssgi_radius);
				render_set_uniform(StringType("uStrength"), g_tier1_render.ssgi_strength);
				render_set_uniform(StringType("uThickness"), 8.0);
			}

			draw_surface_ext((IntType)prevsurf, IntType(0), IntType(0), (RealType)sw / (RealType)rw, (RealType)sh / (RealType)rh, 0.0, c_white, 1.0);

			withOne (obj_shader, global::render_shader_obj, noone)
				shader_clear();
		}
		surface_reset_target();

		// 2. Edge-preserving 3-pass À-Trous separable depth+normal bilateral denoise (strides 1, 2, 4)
		VarType depthsurf = global::render_surface_gbuf_depth;
		VarType normalsurf = global::render_surface_gbuf_normal;
		gpu_set_texrepeat(false);
		gpu_set_texfilter(false);
		gpu_set_blendmode_ext(bm_one, bm_zero);
		global::render_shader_obj = DsMap(global::shader_map).Value(ID_shader_high_ssao_blur);
		withOne (Object, global::render_shader_obj, global::_app->id)
			shader_set(sInt(shader));

		static const RealType giStrides[3] = { 1.0, 2.0, 4.0 };
		for (IntType p = IntType(0); p < IntType(3); p++)
		{
			RealType stepScale = giStrides[p];
			surface_set_target((IntType)s_ssgiTempSurf);
			{
				render_set_projection_ortho(IntType(0), IntType(0), sw, sh, IntType(0));
				withOne (Object, global::render_shader_obj, global::_app->id)
					shader_high_ssao_blur_set(self, depthsurf, normalsurf, stepScale, IntType(0), sw, sh);
				draw_surface_exists(s_ssgiSurf, IntType(0), IntType(0));
			}
			surface_reset_target();
			surface_set_target((IntType)s_ssgiSurf);
			{
				render_set_projection_ortho(IntType(0), IntType(0), sw, sh, IntType(0));
				withOne (Object, global::render_shader_obj, global::_app->id)
					shader_high_ssao_blur_set(self, depthsurf, normalsurf, IntType(0), stepScale, sw, sh);
				draw_surface_exists(s_ssgiTempSurf, IntType(0), IntType(0));
			}
			surface_reset_target();
		}
		withOne (Object, global::render_shader_obj, global::_app->id)
			shader_clear();

		// 3. Composite denoised indirect GI multiplied by TRUE full-res diffuse albedo onto dedicated HDR buffer
		s_ssgiOutSurf = surface_require(s_ssgiOutSurf, rw, rh, false, true);
		VarType resultsurf = s_ssgiOutSurf;
		VarType albedoSurf = surface_exists((IntType)s_albedoSurf) ? s_albedoSurf : prevsurf;
		surface_set_target((IntType)resultsurf);
		{
			draw_clear_alpha(c_black, 0.0);
			render_set_projection_ortho(IntType(0), IntType(0), rw, rh, IntType(0));
			gpu_set_blendmode_ext(bm_one, bm_zero);
			gpu_set_texrepeat(false);
			gpu_set_texfilter(false);

			global::render_shader_obj = DsMap(global::shader_map).Value(ID_shader_high_ssgi_apply);
			withOne (obj_shader, global::render_shader_obj, noone)
			{
				shader_set(self->shader);
				const IntType sGi = (IntType)DsMap(self->sampler_map).Value(StringType("uGiBuffer"));
				const IntType sAlb = (IntType)DsMap(self->sampler_map).Value(StringType("uAlbedoBuffer"));
				const IntType sDepth = (IntType)DsMap(self->sampler_map).Value(StringType("uDepthBuffer"));
				const IntType sMat = (IntType)DsMap(self->sampler_map).Value(StringType("uMaterialBuffer"));

				texture_set_stage(sGi, surface_get_texture((IntType)s_ssgiSurf));
				texture_set_stage(sAlb, surface_get_texture((IntType)albedoSurf));
				texture_set_stage(sDepth, surface_get_texture((IntType)global::render_surface_gbuf_depth));
				texture_set_stage(sMat, surface_get_texture((IntType)global::render_surface_gbuf_mat));

				gpu_set_texfilter_ext(sGi, true);
				gpu_set_texfilter_ext(sAlb, false);
				gpu_set_texfilter_ext(sDepth, false);
				gpu_set_texfilter_ext(sMat, false);

				gpu_set_texrepeat_ext(sGi, false);
				gpu_set_texrepeat_ext(sAlb, false);
				gpu_set_texrepeat_ext(sDepth, false);
				gpu_set_texrepeat_ext(sMat, false);
			}

			draw_surface_exists(prevsurf, IntType(0), IntType(0));

			withOne (obj_shader, global::render_shader_obj, noone)
				shader_clear();
			gpu_set_texfilter(false);
			gpu_set_texrepeat(true);
			gpu_set_blendmode(bm_normal);
			gpu_set_zwriteenable(true);
			gpu_set_ztestenable(true);
		}
		surface_reset_target();
		return resultsurf;
	}

	VarType Tier1RenderRefraction(ScopeAny self, VarType prevsurf)
	{
		if (!Tier1HasRefractionOrCaustics())
			return prevsurf;
		if (!surface_exists((IntType)global::render_surface_gbuf_depth) ||
			!surface_exists((IntType)global::render_surface_gbuf_normal) ||
			!surface_exists((IntType)global::render_surface_gbuf_mat))
			return prevsurf;

		auto* app = global::_app;
		if (!app)
			return prevsurf;

		const IntType rw = max({ IntType(1), (IntType)global::render_width });
		const IntType rh = max({ IntType(1), (IntType)global::render_height });
		const MatrixType projInv = matrix_inverse(global::render_gbuf_proj_matrix);
		const MatrixType viewInv = matrix_inverse(global::render_gbuf_view_matrix);
		RealType animTime;
		if (app->window_state == /*"export_movie"*/ STR(50) || app->window_state == /*"export_image"*/ STR(57))
			animTime = (RealType)app->background_time / 60.0;
		else
			animTime = (RealType)app->background_time / 60.0 + (RealType)current_time() / 1000.0;

		VarType resultsurf = render_high_get_apply_surf();
		surface_set_target((IntType)resultsurf);
		{
			draw_clear_alpha(c_black, 0.0);
			render_set_projection_ortho(IntType(0), IntType(0), rw, rh, IntType(0));
			gpu_set_blendmode_ext(bm_one, bm_zero);
			gpu_set_texrepeat(false);
			gpu_set_texfilter(true);

			global::render_shader_obj = DsMap(global::shader_map).Value(ID_shader_high_refraction);
			withOne (obj_shader, global::render_shader_obj, noone)
			{
				shader_set(self->shader);
				const IntType sDepth = (IntType)DsMap(self->sampler_map).Value(StringType("uDepthBuffer"));
				const IntType sNorm = (IntType)DsMap(self->sampler_map).Value(StringType("uNormalBuffer"));
				const IntType sMat = (IntType)DsMap(self->sampler_map).Value(StringType("uMaterialBuffer"));
				const IntType sOpDepth = (IntType)DsMap(self->sampler_map).Value(StringType("uOpaqueDepthBuffer"));
				const IntType sOpNorm = (IntType)DsMap(self->sampler_map).Value(StringType("uOpaqueNormalBuffer"));

				const BoolType hasOpaque = g_tier1_render.caustics_enable &&
					surface_exists((IntType)s_opaqueDepthSurf) &&
					surface_exists((IntType)s_opaqueNormalSurf);

				texture_set_stage(sDepth, surface_get_texture((IntType)global::render_surface_gbuf_depth));
				texture_set_stage(sNorm, surface_get_texture((IntType)global::render_surface_gbuf_normal));
				texture_set_stage(sMat, surface_get_texture((IntType)global::render_surface_gbuf_mat));
				texture_set_stage(sOpDepth, surface_get_texture((IntType)(hasOpaque ? s_opaqueDepthSurf : global::render_surface_gbuf_depth)));
				texture_set_stage(sOpNorm, surface_get_texture((IntType)(hasOpaque ? s_opaqueNormalSurf : global::render_surface_gbuf_normal)));

				gpu_set_texfilter_ext(sDepth, false);
				gpu_set_texfilter_ext(sNorm, false);
				gpu_set_texfilter_ext(sMat, false);
				gpu_set_texfilter_ext(sOpDepth, false);
				gpu_set_texfilter_ext(sOpNorm, false);
				gpu_set_texrepeat_ext(sDepth, false);
				gpu_set_texrepeat_ext(sNorm, false);
				gpu_set_texrepeat_ext(sMat, false);
				gpu_set_texrepeat_ext(sOpDepth, false);
				gpu_set_texrepeat_ext(sOpNorm, false);

				render_set_uniform_vec2(StringType("uScreenSize"), rw, rh);
				render_set_uniform(StringType("uNear"), global::render_gbuf_near);
				render_set_uniform(StringType("uFar"), global::render_gbuf_far);
				render_set_uniform(StringType("uProjMatrixInv"), projInv);
				render_set_uniform(StringType("uViewMatrixInv"), viewInv);

				render_set_uniform_int(StringType("uRefractEnable"), g_tier1_render.refraction_enable ? IntType(1) : IntType(0));
				render_set_uniform(StringType("uRefractStrength"), g_tier1_render.refraction_strength);
				render_set_uniform(StringType("uRefractDispersion"), g_tier1_render.refraction_dispersion);
				render_set_uniform_int(StringType("uCausticsEnable"), g_tier1_render.caustics_enable ? IntType(1) : IntType(0));
				render_set_uniform(StringType("uCausticsStrength"), g_tier1_render.caustics_strength);
				render_set_uniform(StringType("uCausticsScale"), g_tier1_render.caustics_scale);
				render_set_uniform_int(StringType("uHasOpaqueDepth"), hasOpaque ? IntType(1) : IntType(0));
				render_set_uniform(StringType("uTime"), animTime);
				VecType& sun = app->background_sun_direction;
				render_set_uniform_vec3(StringType("uSunDir"), sun.Real(X_), sun.Real(Y_), sun.Real(Z_));
				render_set_uniform_color(StringType("uSunColor"), app->background_sunlight_color_final, IntType(1));
			}

			draw_surface_exists(prevsurf, IntType(0), IntType(0));

			withOne (obj_shader, global::render_shader_obj, noone)
				shader_clear();
			gpu_set_texfilter(false);
			gpu_set_texrepeat(true);
			gpu_set_blendmode(bm_normal);
		}
		surface_reset_target();
		return resultsurf;
	}

	// =========================================================================
	// Undo/Redo-aware Render Setting Action Callbacks (3082..3108)
	// =========================================================================

	static void Tier1SetBool(ScopeAny self, IntType actionId, BoolType& field, VarType enable, BoolType invShadow = false)
	{
		BoolType oldVal = field;
		BoolType nextVal = (enable > 0);
		if (!(sReal(history_undo) > 0) && !(sReal(history_redo) > 0))
			history_set_var(self, actionId, oldVal ? IntType(1) : IntType(0), nextVal ? IntType(1) : IntType(0), IntType(1));
		field = nextVal;
		if (invShadow)
		{
			extern void render_invalidate_shadow_cache();
			render_invalidate_shadow_cache();
			Tier1InvalidateEvsmCache();
		}
		global::render_samples = -IntType(1);
	}

	static void Tier1SetPercent(ScopeAny self, IntType actionId, RealType& field, RealType val, VarType add, RealType minV, RealType maxV, BoolType invShadow = false)
	{
		RealType oldVal = field;
		if (sReal(history_undo) > 0 || sReal(history_redo) > 0)
			val *= 100.0;
		RealType nextVal = clamp(oldVal * (RealType)add + val / 100.0, minV, maxV);
		if (!(sReal(history_undo) > 0) && !(sReal(history_redo) > 0))
			history_set_var(self, actionId, oldVal, nextVal, IntType(1));
		field = nextVal;
		if (invShadow)
		{
			Tier1InvalidateEvsmCache();
		}
		global::render_samples = -IntType(1);
	}

	static void Tier1SetReal(ScopeAny self, IntType actionId, RealType& field, RealType val, VarType add, RealType minV, RealType maxV, BoolType invShadow = false)
	{
		RealType oldVal = field;
		RealType nextVal = clamp(oldVal * (RealType)add + val, minV, maxV);
		if (!(sReal(history_undo) > 0) && !(sReal(history_redo) > 0))
			history_set_var(self, actionId, oldVal, nextVal, IntType(1));
		field = nextVal;
		if (invShadow)
		{
			Tier1InvalidateEvsmCache();
		}
		global::render_samples = -IntType(1);
	}

	static void Tier1SetInt(ScopeAny self, IntType actionId, IntType& field, VarType val, VarType add, IntType minV, IntType maxV)
	{
		IntType oldVal = field;
		IntType nextVal = (IntType)clamp((IntType)round((RealType)oldVal * (RealType)add + (RealType)val), minV, maxV);
		if (!(sReal(history_undo) > 0) && !(sReal(history_redo) > 0))
			history_set_var(self, actionId, oldVal, nextVal, IntType(1));
		field = nextVal;
		global::render_samples = -IntType(1);
	}

	void action_project_render_atmo_sky_enable(ScopeAny self, VarType enable)
	{
		Tier1SetBool(self, ID_action_project_render_atmo_sky_enable, g_tier1_render.atmo_sky_enable, enable);
	}
	void action_project_render_atmo_sky_turbidity(ScopeAny self, RealType val, VarType add)
	{
		Tier1SetReal(self, ID_action_project_render_atmo_sky_turbidity, g_tier1_render.atmo_sky_turbidity, val, add, 0.5, 4.0);
	}
	void action_project_render_atmo_sky_rayleigh(ScopeAny self, RealType val, VarType add)
	{
		Tier1SetPercent(self, ID_action_project_render_atmo_sky_rayleigh, g_tier1_render.atmo_sky_rayleigh, val, add, 0.0, 3.0);
	}
	void action_project_render_atmo_sky_mie(ScopeAny self, RealType val, VarType add)
	{
		Tier1SetPercent(self, ID_action_project_render_atmo_sky_mie, g_tier1_render.atmo_sky_mie, val, add, 0.0, 3.0);
	}
	void action_project_render_atmo_sky_exposure(ScopeAny self, RealType val, VarType add)
	{
		Tier1SetPercent(self, ID_action_project_render_atmo_sky_exposure, g_tier1_render.atmo_sky_exposure, val, add, 0.25, 3.0);
	}
	void action_project_render_atmo_sky_sun_disc(ScopeAny self, VarType enable)
	{
		Tier1SetBool(self, ID_action_project_render_atmo_sky_sun_disc, g_tier1_render.atmo_sky_sun_disc, enable);
	}

	void action_project_render_ibl_enable(ScopeAny self, VarType enable)
	{
		Tier1SetBool(self, ID_action_project_render_ibl_enable, g_tier1_render.ibl_enable, enable);
	}
	void action_project_render_ibl_diffuse_strength(ScopeAny self, RealType val, VarType add)
	{
		Tier1SetPercent(self, ID_action_project_render_ibl_diffuse_strength, g_tier1_render.ibl_diffuse_strength, val, add, 0.0, 2.0);
	}
	void action_project_render_ibl_specular_strength(ScopeAny self, RealType val, VarType add)
	{
		Tier1SetPercent(self, ID_action_project_render_ibl_specular_strength, g_tier1_render.ibl_specular_strength, val, add, 0.0, 2.0);
	}
	void action_project_render_ibl_use_skybox(ScopeAny self, VarType enable)
	{
		Tier1SetBool(self, ID_action_project_render_ibl_use_skybox, g_tier1_render.ibl_use_skybox, enable);
	}

	void action_project_render_ssgi_enable(ScopeAny self, VarType enable)
	{
		Tier1SetBool(self, ID_action_project_render_ssgi_enable, g_tier1_render.ssgi_enable, enable);
	}
	void action_project_render_ssgi_ratio(ScopeAny self, VarType val)
	{
		RealType oldVal = g_tier1_render.ssgi_ratio;
		RealType nextVal = clamp((RealType)val, 0.5, 1.0);
		if (!(sReal(history_undo) > 0) && !(sReal(history_redo) > 0))
			history_set_var(self, ID_action_project_render_ssgi_ratio, oldVal, nextVal, IntType(1));
		g_tier1_render.ssgi_ratio = nextVal;
		global::render_samples = -IntType(1);
	}
	void action_project_render_ssgi_samples(ScopeAny self, VarType val, VarType add)
	{
		Tier1SetInt(self, ID_action_project_render_ssgi_samples, g_tier1_render.ssgi_samples, val, add, IntType(4), IntType(24));
	}
	void action_project_render_ssgi_steps(ScopeAny self, VarType val, VarType add)
	{
		Tier1SetInt(self, ID_action_project_render_ssgi_steps, g_tier1_render.ssgi_steps, val, add, IntType(4), IntType(24));
	}
	void action_project_render_ssgi_radius(ScopeAny self, RealType val, VarType add)
	{
		Tier1SetReal(self, ID_action_project_render_ssgi_radius, g_tier1_render.ssgi_radius, val, add, 4.0, 120.0);
	}
	void action_project_render_ssgi_strength(ScopeAny self, RealType val, VarType add)
	{
		Tier1SetPercent(self, ID_action_project_render_ssgi_strength, g_tier1_render.ssgi_strength, val, add, 0.0, 3.0);
	}

	void action_project_render_evsm_enable(ScopeAny self, VarType enable)
	{
		Tier1SetBool(self, ID_action_project_render_evsm_enable, g_tier1_render.evsm_enable, enable, true);
	}
	void action_project_render_evsm_blur(ScopeAny self, RealType val, VarType add)
	{
		Tier1SetReal(self, ID_action_project_render_evsm_blur, g_tier1_render.evsm_blur, val, add, 0.5, 6.0, true);
	}
	void action_project_render_evsm_bleed_reduction(ScopeAny self, RealType val, VarType add)
	{
		Tier1SetPercent(self, ID_action_project_render_evsm_bleed_reduction, g_tier1_render.evsm_bleed_reduction, val, add, 0.0, 0.8);
	}

	void action_project_render_gtao_enable(ScopeAny self, VarType enable)
	{
		Tier1SetBool(self, ID_action_project_render_gtao_enable, g_tier1_render.gtao_enable, enable);
	}
	void action_project_render_ao_multibounce(ScopeAny self, RealType val, VarType add)
	{
		Tier1SetPercent(self, ID_action_project_render_ao_multibounce, g_tier1_render.ao_multibounce, val, add, 0.0, 1.0);
	}

	void action_project_render_refraction_enable(ScopeAny self, VarType enable)
	{
		Tier1SetBool(self, ID_action_project_render_refraction_enable, g_tier1_render.refraction_enable, enable);
	}
	void action_project_render_refraction_strength(ScopeAny self, RealType val, VarType add)
	{
		Tier1SetPercent(self, ID_action_project_render_refraction_strength, g_tier1_render.refraction_strength, val, add, 0.0, 2.0);
	}
	void action_project_render_refraction_dispersion(ScopeAny self, RealType val, VarType add)
	{
		Tier1SetPercent(self, ID_action_project_render_refraction_dispersion, g_tier1_render.refraction_dispersion, val, add, 0.0, 1.0);
	}
	void action_project_render_caustics_enable(ScopeAny self, VarType enable)
	{
		Tier1SetBool(self, ID_action_project_render_caustics_enable, g_tier1_render.caustics_enable, enable);
	}
	void action_project_render_caustics_strength(ScopeAny self, RealType val, VarType add)
	{
		Tier1SetPercent(self, ID_action_project_render_caustics_strength, g_tier1_render.caustics_strength, val, add, 0.0, 2.0);
	}
	void action_project_render_caustics_scale(ScopeAny self, RealType val, VarType add)
	{
		Tier1SetPercent(self, ID_action_project_render_caustics_scale, g_tier1_render.caustics_scale, val, add, 0.25, 4.0);
	}
}
