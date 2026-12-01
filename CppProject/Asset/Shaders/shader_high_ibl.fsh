/// shader_high_ibl
/// @desc Physically-Based Image-Based Lighting (True Albedo + Split-Sum Fresnel GGX + Sky/HDRI)

varying vec2 vTexCoord;

uniform sampler2D uDepthBuffer;
uniform sampler2D uNormalBuffer;
uniform sampler2D uMaterialBuffer;
uniform sampler2D uAlbedoBuffer;
uniform sampler2D uSsaoBuffer;
uniform sampler2D uEnvTexture;

uniform float uNear;
uniform float uFar;
uniform mat4 uProjMatrixInv;
uniform mat4 uViewMatrixInv;

uniform vec3 uSunDir;
uniform vec4 uSkyColor;
uniform vec4 uHorizonColor;
uniform vec4 uGroundColor;
uniform vec4 uAtmoParams;
uniform vec4 uIblParams;
uniform int uUseAtmoSky;
uniform int uUseEnvTex;
uniform int uHasSsao;
uniform int uTonemapActive;
uniform float uEnvRotation;

#include "atmo_sky_common.glsl"

float unpackDepthIbl(vec4 c)
{
	return c.r + c.g / 255.0 + c.b / (255.0 * 255.0);
}

vec3 unpackNormalIbl(vec4 c)
{
	return normalize(c.rgb * 2.0 - 1.0);
}

float transformDepthIbl(float depth)
{
	return (uFar - (uNear * uFar) / (depth * (uFar - uNear) + uNear)) / (uFar - uNear);
}

vec3 posFromBufferIbl(vec2 coord, float depth)
{
	vec4 pos = uProjMatrixInv * vec4(coord.x * 2.0 - 1.0, 1.0 - coord.y * 2.0, transformDepthIbl(depth), 1.0);
	return pos.xyz / max(abs(pos.w), 0.0001);
}

// Karis 2014 Epic Games analytical Split-Sum GGX BRDF LUT approximation
vec3 envBrdfApprox(vec3 specF0, float roughness, float ndotv)
{
	vec4 c0 = vec4(-1.0, -0.0275, -0.572, 0.022);
	vec4 c1 = vec4(1.0, 0.0425, 1.04, -0.04);
	vec4 r = roughness * c0 + c1;
	float a004 = min(r.x * r.x, exp2(-9.28 * ndotv)) * r.x + r.y;
	vec2 ab = vec2(-1.04, 1.04) * a004 + r.zw;
	return specF0 * ab.x + vec3(ab.y);
}

vec3 evalEnvDir(vec3 worldDir, float roughAmt)
{
	vec3 d = normalize(worldDir);
	if (uUseEnvTex > 0)
	{
		float ca = cos(uEnvRotation);
		float sa = sin(uEnvRotation);
		vec3 rd = vec3(d.x * ca - d.y * sa, d.x * sa + d.y * ca, d.z);
		vec2 uv = dirToEquirectUV(rd);
		vec3 c0 = texture2D(/* lod0 */uEnvTexture, uv).rgb;
		if (roughAmt > 0.06)
		{
			float spread = roughAmt * 0.10;
			vec3 c1 = texture2D(/* lod0 */uEnvTexture, vec2(fract(uv.x + spread), clamp(uv.y + spread * 0.5, 0.002, 0.998))).rgb;
			vec3 c2 = texture2D(/* lod0 */uEnvTexture, vec2(fract(uv.x - spread), clamp(uv.y - spread * 0.5, 0.002, 0.998))).rgb;
			vec3 c3 = texture2D(/* lod0 */uEnvTexture, vec2(fract(uv.x + spread * 0.5), clamp(uv.y - spread, 0.002, 0.998))).rgb;
			vec3 c4 = texture2D(/* lod0 */uEnvTexture, vec2(fract(uv.x - spread * 0.5), clamp(uv.y + spread, 0.002, 0.998))).rgb;
			return (c0 * 2.0 + c1 + c2 + c3 + c4) / 6.0;
		}
		return c0;
	}

	if (uUseAtmoSky > 0)
	{
		vec3 sky = evalPhysicalAtmosphere(
			d,
			uSunDir,
			uAtmoParams.x,
			uAtmoParams.y,
			uAtmoParams.z,
			uAtmoParams.w,
			uSkyColor.rgb,
			uHorizonColor.rgb,
			uGroundColor.rgb,
			(roughAmt < 0.22) ? 1 : 0,
			uTonemapActive
		);
		if (roughAmt > 0.08)
		{
			vec3 upS = evalPhysicalAtmosphere(vec3(0.0, 0.0, 1.0), uSunDir, uAtmoParams.x, uAtmoParams.y, uAtmoParams.z, uAtmoParams.w, uSkyColor.rgb, uHorizonColor.rgb, uGroundColor.rgb, 0, uTonemapActive);
			vec3 dnS = max(uGroundColor.rgb, vec3(0.06, 0.07, 0.08)) * (0.12 + 0.55 * smoothstep(-0.12, 0.25, uSunDir.z));
			vec3 hemi = mix(dnS, upS, clamp(d.z * 0.5 + 0.5, 0.0, 1.0));
			sky = mix(sky, hemi, roughAmt * 0.65);
		}
		return sky;
	}

	// Procedural Minecraft sky + horizon + subtle ground bounce
	float upT = clamp(d.z, 0.0, 1.0);
	vec3 skyGrad = mix(uHorizonColor.rgb, uSkyColor.rgb, pow(upT, 0.65));
	float cosSun = max(0.0, dot(d, normalize(uSunDir)));
	float sunSpecPow = mix(128.0, 6.0, roughAmt);
	float sunDay = smoothstep(-0.1, 0.2, uSunDir.z);
	skyGrad += vec3(1.0, 0.94, 0.84) * pow(cosSun, sunSpecPow) * mix(1.1, 0.18, roughAmt) * sunDay;
	if (d.z < 0.0)
	{
		float gT = smoothstep(0.0, -0.35, d.z);
		skyGrad = mix(skyGrad, uGroundColor.rgb * (0.20 + 0.70 * sunDay), gT);
	}
	return max(skyGrad, vec3(0.0));
}

void main()
{
	vec4 baseCol = texture2D(/* lod0 */gm_BaseTexture, vTexCoord);
	vec4 depthTex = texture2D(/* lod0 */uDepthBuffer, vTexCoord);
	if (depthTex.a < 0.99)
	{
		gl_FragColor = baseCol;
		return;
	}

	vec4 matTex = texture2D(/* lod0 */uMaterialBuffer, vTexCoord);
	float brMask = matTex.r;
	float reflectivity = clamp(matTex.g, 0.0, 1.0);
	float isWater = matTex.b;

	vec3 albedo = clamp(texture2D(/* lod0 */uAlbedoBuffer, vTexCoord).rgb, vec3(0.0), vec3(1.0));

	float originDepth = unpackDepthIbl(depthTex);
	vec3 viewPos = posFromBufferIbl(vTexCoord, originDepth);
	vec3 Nv = unpackNormalIbl(texture2D(/* lod0 */uNormalBuffer, vTexCoord));
	vec3 Vv = normalize(-viewPos);
	vec3 Rv = normalize(reflect(-Vv, Nv));

	vec4 nw4 = uViewMatrixInv * vec4(Nv, 0.0);
	vec3 Nw = normalize(nw4.xyz);
	vec4 rw4 = uViewMatrixInv * vec4(Rv, 0.0);
	vec3 Rw = normalize(rw4.xyz);

	float ao = 1.0;
	if (uHasSsao > 0)
	{
		vec3 ssaoSample = texture2D(/* lod0 */uSsaoBuffer, vTexCoord).rgb;
		ao = clamp(dot(ssaoSample, vec3(0.3333, 0.3333, 0.3334)), 0.0, 1.0);
	}

	float ndotv = clamp(dot(Nv, Vv), 0.001, 1.0);
	float roughness = clamp(1.0 - reflectivity, 0.04, 0.98);
	float metalEst = smoothstep(0.58, 0.94, reflectivity) * (1.0 - isWater);
	if (isWater > 0.5)
	{
		roughness = 0.05;
		metalEst = 0.0;
	}

	vec3 specF0 = mix(vec3(0.04), max(albedo, vec3(0.04)), metalEst);
	if (isWater > 0.5)
		specF0 = vec3(0.02);

	vec3 envBrdf = envBrdfApprox(specF0, roughness, ndotv);
	vec3 kS = clamp(envBrdf, vec3(0.0), vec3(1.0));
	vec3 kD = (vec3(1.0) - kS) * (1.0 - metalEst);

	vec3 col = baseCol.rgb;

	// 1. Physically-based Diffuse Irradiance IBL multiplied by TRUE scene diffuse albedo!
	float diffStrength = max(0.0, uIblParams.x);
	if (diffStrength > 0.001 && isWater < 0.5 && brMask > 0.01)
	{
		vec3 irrDir = evalEnvDir(Nw, 0.92);
		vec3 irrUp = evalEnvDir(vec3(0.0, 0.0, 1.0), 0.95);
		vec3 irrDn = evalEnvDir(vec3(0.0, 0.0, -1.0), 0.95);
		vec3 irradiance = irrDir * 0.60 + mix(irrDn, irrUp, Nw.z * 0.5 + 0.5) * 0.40;
		col += albedo * kD * irradiance * (diffStrength * 0.55 * ao * brMask);
	}

	// 2. Physically-based Split-Sum Specular IBL (energy-conserving Fresnel + roughness + AO horizon)
	float specStrength = max(0.0, uIblParams.y);
	if (specStrength > 0.001 && reflectivity > 0.03)
	{
		float specAo = clamp(pow(max(ndotv + ao, 0.001), exp2(-16.0 * roughness - 1.0)) - 1.0 + ao, 0.0, 1.0);
		vec3 envSpec = evalEnvDir(Rw, roughness);
		// Fade out very rough plastic/stone specular cleanly so matte surfaces don't turn shiny
		float glossGate = smoothstep(0.04, 0.30, reflectivity);
		col += envSpec * envBrdf * (specStrength * specAo * glossGate);
	}

	gl_FragColor = vec4(max(col, vec3(0.0)), baseCol.a);
}
