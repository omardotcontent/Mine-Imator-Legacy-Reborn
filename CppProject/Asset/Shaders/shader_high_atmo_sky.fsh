/// shader_high_atmo_sky
/// @desc Physically-Based Atmospheric Sky (Nishita / Hillaire Rayleigh + Mie + Ozone)

varying vec2 vTexCoord;

uniform mat4 uProjMatrixInv;
uniform mat4 uViewMatrixInv;
uniform vec3 uSunDir;
uniform vec4 uSkyColor;
uniform vec4 uHorizonColor;
uniform vec4 uGroundColor;
uniform vec4 uAtmoParams;
uniform int uDrawSunDisc;
uniform int uTonemapActive;

#include "atmo_sky_common.glsl"

void main()
{
	vec2 ndc = vec2(vTexCoord.x * 2.0 - 1.0, 1.0 - vTexCoord.y * 2.0);
	vec4 vp = uProjMatrixInv * vec4(ndc, 0.5, 1.0);
	vec3 viewDir = normalize(vp.xyz / max(abs(vp.w), 0.0001));
	vec4 wd = uViewMatrixInv * vec4(viewDir, 0.0);
	vec3 worldDir = normalize(wd.xyz);

	vec3 col = evalPhysicalAtmosphere(
		worldDir,
		uSunDir,
		uAtmoParams.x,
		uAtmoParams.y,
		uAtmoParams.z,
		uAtmoParams.w,
		uSkyColor.rgb,
		uHorizonColor.rgb,
		uGroundColor.rgb,
		uDrawSunDisc,
		uTonemapActive
	);

	gl_FragColor = vec4(col, 1.0);
}
