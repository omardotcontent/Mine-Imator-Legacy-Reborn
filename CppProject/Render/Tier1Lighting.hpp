#pragma once

#include "Generated/Scripts.hpp"
#include <cstdint>

namespace CppProject
{
	// Custom shader IDs (distinct from ID_shader_sky_clouds = 3015)
	inline constexpr IntType ID_shader_high_atmo_sky   = 3120;
	inline constexpr IntType ID_shader_high_ibl        = 3121;
	inline constexpr IntType ID_shader_high_ssgi       = 3122;
	inline constexpr IntType ID_shader_high_evsm_blur  = 3123;
	inline constexpr IntType ID_shader_high_refraction = 3124;
	inline constexpr IntType ID_shader_high_ssgi_apply = 3125;

	// Custom script action IDs (allocated after 3081)
	inline constexpr IntType ID_action_project_render_atmo_sky_enable       = 3082;
	inline constexpr IntType ID_action_project_render_atmo_sky_turbidity    = 3083;
	inline constexpr IntType ID_action_project_render_atmo_sky_rayleigh     = 3084;
	inline constexpr IntType ID_action_project_render_atmo_sky_mie          = 3085;
	inline constexpr IntType ID_action_project_render_atmo_sky_exposure     = 3086;
	inline constexpr IntType ID_action_project_render_atmo_sky_sun_disc     = 3087;

	inline constexpr IntType ID_action_project_render_ibl_enable            = 3088;
	inline constexpr IntType ID_action_project_render_ibl_diffuse_strength  = 3089;
	inline constexpr IntType ID_action_project_render_ibl_specular_strength = 3090;
	inline constexpr IntType ID_action_project_render_ibl_use_skybox        = 3091;

	inline constexpr IntType ID_action_project_render_ssgi_enable           = 3092;
	inline constexpr IntType ID_action_project_render_ssgi_ratio            = 3093;
	inline constexpr IntType ID_action_project_render_ssgi_samples          = 3094;
	inline constexpr IntType ID_action_project_render_ssgi_steps            = 3095;
	inline constexpr IntType ID_action_project_render_ssgi_radius           = 3096;
	inline constexpr IntType ID_action_project_render_ssgi_strength         = 3097;

	inline constexpr IntType ID_action_project_render_evsm_enable           = 3098;
	inline constexpr IntType ID_action_project_render_evsm_blur             = 3099;
	inline constexpr IntType ID_action_project_render_evsm_bleed_reduction  = 3100;

	inline constexpr IntType ID_action_project_render_gtao_enable           = 3101;
	inline constexpr IntType ID_action_project_render_ao_multibounce        = 3102;

	inline constexpr IntType ID_action_project_render_refraction_enable     = 3103;
	inline constexpr IntType ID_action_project_render_refraction_strength   = 3104;
	inline constexpr IntType ID_action_project_render_refraction_dispersion = 3105;
	inline constexpr IntType ID_action_project_render_caustics_enable       = 3106;
	inline constexpr IntType ID_action_project_render_caustics_strength     = 3107;
	inline constexpr IntType ID_action_project_render_caustics_scale        = 3108;

	struct Tier1RenderSettings
	{
		// Physically-Based Atmospheric Sky (Rayleigh + Mie)
		BoolType atmo_sky_enable = false;
		RealType atmo_sky_turbidity = 1.5;
		RealType atmo_sky_rayleigh = 1.0;
		RealType atmo_sky_mie = 1.0;
		RealType atmo_sky_exposure = 1.0;
		BoolType atmo_sky_sun_disc = true;

		// Image-Based Lighting (Procedural Sky / HDRI Skybox)
		BoolType ibl_enable = false;
		RealType ibl_diffuse_strength = 0.35;
		RealType ibl_specular_strength = 0.65;
		BoolType ibl_use_skybox = true;

		// Screen-Space Global Illumination (SSGI)
		BoolType ssgi_enable = false;
		RealType ssgi_ratio = 0.5;
		IntType  ssgi_samples = 8;
		IntType  ssgi_steps = 10;
		RealType ssgi_radius = 36.0;
		RealType ssgi_strength = 0.85;

		// EVSM-4 Smooth Sun Shadows
		BoolType evsm_enable = false;
		RealType evsm_blur = 2.0;
		RealType evsm_bleed_reduction = 0.25;

		// GTAO + Multi-Bounce AO
		BoolType gtao_enable = false;
		RealType ao_multibounce = 0.5;

		// Screen-Space Water Refraction + Caustics
		BoolType refraction_enable = false;
		RealType refraction_strength = 0.65;
		RealType refraction_dispersion = 0.20;
		BoolType caustics_enable = false;
		RealType caustics_strength = 0.70;
		RealType caustics_scale = 1.0;
	};

	extern Tier1RenderSettings g_tier1_render;
	extern BoolType g_tier1_skip_water_depth;

	// Lifecycle, serialization & cache
	void Tier1ResetSettings();
	void Tier1SaveSettingsJson();
	void Tier1LoadSettingsJson(VarType map);
	void Tier1InitShaders();
	void Tier1InvalidateEvsmCache();
	void Tier1FreeSurfaces();
	BoolType Tier1NeedsGBuffer();
	BoolType Tier1HasRefractionOrCaustics();

	// Pipeline passes & uniform binders
	void Tier1CaptureSceneAlbedo(VarType srcSurf);
	void Tier1RenderOpaqueGBuffer(ScopeAny self, VarType gw, VarType gh);
	void Tier1RenderAtmoSky(ScopeAny self);
	void Tier1UpdateSunEvsm(VarType depthSurf, BoolType isNear, uint64_t shadowKey, RealType dCenter, RealType zoomScale);
	void Tier1BindSunEvsmUniforms(ScopeAny self);
	void Tier1BindSsaoGtaoUniforms(ScopeAny self);
	void Tier1BindSsrAtmoUniforms(ScopeAny self);
	VarType Tier1RenderIbl(ScopeAny self, VarType prevsurf, VarType ssaosurf);
	VarType Tier1RenderSsgi(ScopeAny self, VarType prevsurf);
	VarType Tier1RenderRefraction(ScopeAny self, VarType prevsurf);

	// Render Setting UI actions (registered in Mappings.cpp)
	void action_project_render_atmo_sky_enable(ScopeAny self, VarType enable);
	void action_project_render_atmo_sky_turbidity(ScopeAny self, RealType val, VarType add);
	void action_project_render_atmo_sky_rayleigh(ScopeAny self, RealType val, VarType add);
	void action_project_render_atmo_sky_mie(ScopeAny self, RealType val, VarType add);
	void action_project_render_atmo_sky_exposure(ScopeAny self, RealType val, VarType add);
	void action_project_render_atmo_sky_sun_disc(ScopeAny self, VarType enable);

	void action_project_render_ibl_enable(ScopeAny self, VarType enable);
	void action_project_render_ibl_diffuse_strength(ScopeAny self, RealType val, VarType add);
	void action_project_render_ibl_specular_strength(ScopeAny self, RealType val, VarType add);
	void action_project_render_ibl_use_skybox(ScopeAny self, VarType enable);

	void action_project_render_ssgi_enable(ScopeAny self, VarType enable);
	void action_project_render_ssgi_ratio(ScopeAny self, VarType val);
	void action_project_render_ssgi_samples(ScopeAny self, VarType val, VarType add);
	void action_project_render_ssgi_steps(ScopeAny self, VarType val, VarType add);
	void action_project_render_ssgi_radius(ScopeAny self, RealType val, VarType add);
	void action_project_render_ssgi_strength(ScopeAny self, RealType val, VarType add);

	void action_project_render_evsm_enable(ScopeAny self, VarType enable);
	void action_project_render_evsm_blur(ScopeAny self, RealType val, VarType add);
	void action_project_render_evsm_bleed_reduction(ScopeAny self, RealType val, VarType add);

	void action_project_render_gtao_enable(ScopeAny self, VarType enable);
	void action_project_render_ao_multibounce(ScopeAny self, RealType val, VarType add);

	void action_project_render_refraction_enable(ScopeAny self, VarType enable);
	void action_project_render_refraction_strength(ScopeAny self, RealType val, VarType add);
	void action_project_render_refraction_dispersion(ScopeAny self, RealType val, VarType add);
	void action_project_render_caustics_enable(ScopeAny self, VarType enable);
	void action_project_render_caustics_strength(ScopeAny self, RealType val, VarType add);
	void action_project_render_caustics_scale(ScopeAny self, RealType val, VarType add);
}
