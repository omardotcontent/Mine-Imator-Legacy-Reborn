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

uniform int uFogShow;
uniform vec4 uFogColor;
uniform vec4 uFogParams; // x=fogScaleMath, y=fogScatter, z=camZ, w=camFar
uniform vec4 uFogScatterColor;
uniform int uHeightFogEnable;
uniform vec4 uHeightFogParams; // x=heightFogHeight, y=heightFogDensity
uniform vec4 uHeightFogColor;

#include "atmo_sky_common.glsl"

float evalSkyMiePhase(float cosTheta, float g)
{
	float g2 = g * g;
	float den = max(0.004, 1.0 + g2 - 2.0 * g * cosTheta);
	return (1.0 - g2) / (4.0 * 3.14159265 * pow(den, 1.5));
}

float evalSkyHeightMist(vec3 worldDir, float camZ, float fogHeight, float fogDensity, float farDist)
{
	if (fogDensity <= 0.0001)
		return 0.0;
	float dist = clamp(farDist, 4000.0, 30000.0);
	float b = 1.0 / 120.0;
	float h0 = camZ - fogHeight;
	float h1 = (camZ + worldDir.z * dist) - fogHeight;
	float dh = h1 - h0;
	float avgDens = 0.0;
	if (h0 <= 0.0 && h1 <= 0.0)
	{
		avgDens = 1.0;
	}
	else if (h0 >= 0.0 && h1 >= 0.0)
	{
		float bdh = b * dh;
		if (abs(bdh) > 0.001)
			avgDens = (exp(-b * h0) - exp(-b * h1)) / bdh;
		else
			avgDens = exp(-b * 0.5 * (h0 + h1));
	}
	else
	{
		float tCross = clamp(-h0 / dh, 0.0, 1.0);
		float belowFrac = (h0 < 0.0) ? tCross : (1.0 - tCross);
		float aboveFrac = 1.0 - belowFrac;
		float hTop = max(h0, h1);
		float bhTop = max(b * hTop, 0.0001);
		float aboveAvg = (1.0 - exp(-bhTop)) / bhTop;
		avgDens = belowFrac + aboveFrac * aboveAvg;
	}
	float opticalDepth = dist * clamp(avgDens, 0.0, 1.0) * (fogDensity * 0.0022);
	return clamp(1.0 - exp(-opticalDepth), 0.0, 1.0);
}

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

	// Blend sky horizon fog and low-lying height mist matching shader_high_fog / shader_high_fog_apply
	float skyFog = 0.0;
	if (uFogShow > 0)
	{
		float fogSpan = clamp(uFogParams.x * 0.22, 0.015, 0.85);
		float hNorm = clamp(worldDir.z / fogSpan, 0.0, 1.0);
		skyFog = (worldDir.z <= 0.0) ? 1.0 : pow(1.0 - hNorm, 2.2);
	}

	float heightMist = 0.0;
	if (uHeightFogEnable > 0)
		heightMist = evalSkyHeightMist(worldDir, uFogParams.z, uHeightFogParams.x, uHeightFogParams.y, uFogParams.w);

	float totalFog = clamp(1.0 - (1.0 - skyFog) * (1.0 - heightMist), 0.0, 1.0);
	if (totalFog > 0.0001)
	{
		vec3 sDir = normalize(uSunDir);
		float sunVis = smoothstep(-0.14, 0.14, sDir.z);
		float cosT = clamp(dot(worldDir, sDir), -1.0, 1.0);
		float mieTight = clamp(evalSkyMiePhase(cosT, 0.72) * 0.45, 0.0, 1.0);
		float mieBroad = clamp(evalSkyMiePhase(cosT, 0.32) * 1.15, 0.0, 1.0);
		float sunScatter = clamp((mieTight * 0.70 + mieBroad * 0.45) * sunVis, 0.0, 1.0);

		float scatterAmt = clamp(sunScatter * uFogParams.y, 0.0, 1.5);
		float scatterMix = clamp(scatterAmt * 0.85, 0.0, 1.0);
		float scatterGlow = max(0.0, scatterAmt - 0.35) * 0.45;

		vec3 distCol = mix(uFogColor.rgb, uFogScatterColor.rgb, scatterMix) + uFogScatterColor.rgb * (scatterGlow * skyFog);
		vec3 mistCol = mix(uHeightFogColor.rgb, uFogScatterColor.rgb, clamp(scatterMix * 0.75, 0.0, 1.0)) + uFogScatterColor.rgb * (scatterGlow * 0.65 * heightMist);
		float mistShare = (skyFog + heightMist > 0.0001) ? (heightMist / (skyFog + heightMist)) : 0.0;
		vec3 fogCol = max(mix(distCol, mistCol, mistShare), vec3(0.0));

		col = mix(col, fogCol, totalFog);
	}

	gl_FragColor = vec4(col, 1.0);
}
