/// shader_high_refraction
/// @desc Screen-Space Water Refraction, Chromatic Dispersion & Animated World-Space Caustics

varying vec2 vTexCoord;

uniform sampler2D uDepthBuffer;
uniform sampler2D uNormalBuffer;
uniform sampler2D uMaterialBuffer;
uniform sampler2D uOpaqueDepthBuffer;
uniform sampler2D uOpaqueNormalBuffer;

uniform vec2 uScreenSize;
uniform float uNear;
uniform float uFar;
uniform mat4 uProjMatrixInv;
uniform mat4 uViewMatrixInv;

uniform int uRefractEnable;
uniform float uRefractStrength;
uniform float uRefractDispersion;
uniform int uCausticsEnable;
uniform float uCausticsStrength;
uniform float uCausticsScale;
uniform int uHasOpaqueDepth;
uniform float uTime;
uniform vec3 uSunDir;
uniform vec4 uSunColor;

float unpackDepthRefr(vec4 c)
{
	return c.r + c.g / 255.0 + c.b / (255.0 * 255.0);
}

vec3 unpackNormalRefr(vec4 c)
{
	return normalize(c.rgb * 2.0 - 1.0);
}

float transformDepthRefr(float depth)
{
	return (uFar - (uNear * uFar) / (depth * (uFar - uNear) + uNear)) / (uFar - uNear);
}

vec3 posFromBufferRefr(vec2 coord, float depth)
{
	vec4 pos = uProjMatrixInv * vec4(coord.x * 2.0 - 1.0, 1.0 - coord.y * 2.0, transformDepthRefr(depth), 1.0);
	return pos.xyz / max(abs(pos.w), 0.0001);
}

vec2 hash22Caustic(vec2 p)
{
	vec3 p3 = fract(vec3(p.xyx) * vec3(0.1031, 0.1030, 0.0973));
	p3 += dot(p3, p3.yzx + 33.33);
	return fract((p3.xx + p3.yz) * p3.zy);
}

float voronoiCaustic(vec2 p, float t)
{
	vec2 n = floor(p);
	vec2 f = fract(p);
	float md1 = 8.0;
	float md2 = 8.0;
	for (int j = 0; j < 3; j++)
	{
		for (int i = 0; i < 3; i++)
		{
			vec2 g = vec2(float(i) - 1.0, float(j) - 1.0);
			vec2 rnd = hash22Caustic(n + g);
			vec2 o = 0.5 + 0.42 * sin(t * 1.45 + 6.2831853 * rnd);
			vec2 r = g + o - f;
			float d = dot(r, r);
			if (d < md1)
			{
				md2 = md1;
				md1 = d;
			}
			else if (d < md2)
			{
				md2 = d;
			}
		}
	}
	float edge = sqrt(md2) - sqrt(md1);
	return pow(clamp(1.0 - edge * 2.2, 0.0, 1.0), 3.0);
}

float evalCausticPattern(vec3 worldPos, vec3 lightDir, float t, float sc)
{
	// Project along incoming sun/moon direction onto the 3D underwater block surface
	float sz = max(abs(lightDir.z), 0.25);
	vec2 proj = (worldPos.xy - lightDir.xy * (worldPos.z / sz)) * (0.14 * max(0.1, sc));
	float c1 = voronoiCaustic(proj + vec2(t * 0.16, t * 0.11), t);
	float c2 = voronoiCaustic(proj * 1.37 - vec2(t * 0.13, -t * 0.19) + vec2(3.7, 9.2), t * 1.18);
	return clamp((c1 + c2) * 0.65, 0.0, 1.5);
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
	float isWater = matTex.b;
	if (isWater < 0.5)
	{
		gl_FragColor = baseCol;
		return;
	}

	float originDepth = unpackDepthRefr(depthTex);
	vec3 viewPos = posFromBufferRefr(vTexCoord, originDepth);
	vec3 Nv = unpackNormalRefr(texture2D(/* lod0 */uNormalBuffer, vTexCoord));
	vec4 wp4 = uViewMatrixInv * vec4(viewPos, 1.0);
	vec3 worldPos = wp4.xyz;

	vec3 col = baseCol.rgb;
	vec2 refrUV = vTexCoord;

	// 1. Screen-Space Water Refraction + Chromatic Dispersion
	if (uRefractEnable > 0 && uRefractStrength > 0.001)
	{
		// Perturbation from view-space water normal + subtle wave motion
		vec2 wave = vec2(
			sin(worldPos.x * 0.45 + worldPos.y * 0.25 + uTime * 2.6),
			cos(worldPos.y * 0.42 - worldPos.x * 0.31 + uTime * 2.2)
		);
		vec2 perturb = Nv.xy * 0.65 + wave * 0.35;
		float distFade = clamp(45.0 / max(viewPos.z, 12.0), 0.15, 1.0);
		vec2 baseOff = perturb * (0.012 * uRefractStrength * distFade);
		vec2 edgeFade = smoothstep(vec2(0.0), vec2(0.05), vTexCoord) * (vec2(1.0) - smoothstep(vec2(0.95), vec2(1.0), vTexCoord));
		baseOff *= edgeFade.x * edgeFade.y;

		float disp = clamp(uRefractDispersion, 0.0, 1.0) * 0.35;
		vec2 uvR = clamp(vTexCoord + baseOff * (1.0 + disp), vec2(0.002), vec2(0.998));
		vec2 uvG = clamp(vTexCoord + baseOff, vec2(0.002), vec2(0.998));
		vec2 uvB = clamp(vTexCoord + baseOff * (1.0 - disp), vec2(0.002), vec2(0.998));

		// Reject refracted samples individually per channel so foreground shores never bleed RGB fringes
		float dR = unpackDepthRefr(texture2D(/* lod0 */uDepthBuffer, uvR));
		float wR = texture2D(/* lod0 */uMaterialBuffer, uvR).b;
		float dG = unpackDepthRefr(texture2D(/* lod0 */uDepthBuffer, uvG));
		float wG = texture2D(/* lod0 */uMaterialBuffer, uvG).b;
		float dB = unpackDepthRefr(texture2D(/* lod0 */uDepthBuffer, uvB));
		float wB = texture2D(/* lod0 */uMaterialBuffer, uvB).b;

		vec2 safeR = (wR > 0.5 || dR >= originDepth - 0.0005) ? uvR : vTexCoord;
		vec2 safeG = (wG > 0.5 || dG >= originDepth - 0.0005) ? uvG : vTexCoord;
		vec2 safeB = (wB > 0.5 || dB >= originDepth - 0.0005) ? uvB : vTexCoord;
		refrUV = safeG;

		vec3 refrCol = vec3(
			texture2D(/* lod0 */gm_BaseTexture, safeR).r,
			texture2D(/* lod0 */gm_BaseTexture, safeG).g,
			texture2D(/* lod0 */gm_BaseTexture, safeB).b
		);
		col = mix(col, refrCol, clamp(uRefractStrength * 0.65, 0.0, 0.85));
	}

	// 2. Animated Sun & Moonlight Caustics projected onto underwater blocks (not flat on the water surface)
	if (uCausticsEnable > 0 && uCausticsStrength > 0.001 && uHasOpaqueDepth > 0)
	{
		vec2 causticUV = refrUV;
		vec4 underDepthTex = texture2D(/* lod0 */uOpaqueDepthBuffer, causticUV);
		float underDepth = unpackDepthRefr(underDepthTex);
		if (underDepthTex.a < 0.99 || underDepth <= originDepth + 0.00004)
		{
			causticUV = vTexCoord;
			underDepthTex = texture2D(/* lod0 */uOpaqueDepthBuffer, causticUV);
			underDepth = unpackDepthRefr(underDepthTex);
		}

		// Only apply caustics where an actual underwater block exists behind the water surface
		if (underDepthTex.a >= 0.99 && underDepth > originDepth + 0.00004)
		{
			vec3 underViewPos = posFromBufferRefr(causticUV, underDepth);
			float pathLen = underViewPos.z - viewPos.z;
			if (pathLen > 0.25)
			{
				vec3 underWorldPos = (uViewMatrixInv * vec4(underViewPos, 1.0)).xyz;
				vec3 underViewNorm = unpackNormalRefr(texture2D(/* lod0 */uOpaqueNormalBuffer, causticUV));
				vec3 underWorldNorm = normalize((uViewMatrixInv * vec4(underViewNorm, 0.0)).xyz);

				float sunElev = smoothstep(-0.05, 0.25, uSunDir.z);
				float moonElev = smoothstep(0.05, 0.35, -uSunDir.z) * 0.28;
				float lightVis = max(sunElev, moonElev);
				vec3 lightDir = (uSunDir.z >= -0.05) ? normalize(uSunDir) : normalize(-uSunDir);

				// Project caustics onto light-facing underwater surfaces (floor + submerged walls)
				float facing = smoothstep(0.02, 0.35, dot(underWorldNorm, lightDir));
				float waterColDepth = max(0.0, worldPos.z - underWorldPos.z);
				float effectiveDepth = max(waterColDepth, pathLen * 0.35);
				float shallowFade = smoothstep(0.4, 5.0, effectiveDepth);
				float deepFade = exp(-effectiveDepth * 0.0045);
				float distFade = 1.0 - smoothstep(420.0, 1300.0, underViewPos.z);

				// Subtly suppress caustics in deeply shadowed underwater interiors
				float underLuma = dot(col, vec3(0.2126, 0.7152, 0.0722));
				float litWeight = mix(0.22, 1.0, smoothstep(0.015, 0.16, underLuma));

				float caustic = evalCausticPattern(underWorldPos, lightDir, uTime, uCausticsScale);
				vec3 dayTint = mix(vec3(0.45, 0.85, 1.0), max(uSunColor.rgb, vec3(0.35)), 0.65);
				vec3 nightTint = vec3(0.32, 0.52, 0.88);
				vec3 cTint = mix(nightTint, dayTint, sunElev);
				col += cTint * caustic * (uCausticsStrength * 0.58 * lightVis * distFade * facing * shallowFade * deepFade * litWeight);
			}
		}
	}

	gl_FragColor = vec4(max(col, vec3(0.0)), baseCol.a);
}
