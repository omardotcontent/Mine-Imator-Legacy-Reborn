#define MAXSTEPS 96

varying vec2 vTexCoord;

uniform sampler2D uDepthBuffer;
uniform sampler2D uNormalBuffer;
uniform sampler2D uMaterialBuffer;

uniform vec2 uScreenSize;
uniform float uNear;
uniform float uFar;
uniform mat4 uProjMatrix;
uniform mat4 uProjMatrixInv;
uniform mat4 uViewMatrixInv;

uniform int uSteps;
uniform float uMaxDist;
uniform float uThickness;
uniform float uStrength;
uniform float uFresnel;
uniform int uWaterOnly;
uniform vec4 uSkyColor;
uniform vec4 uHorizonColor;
uniform vec4 uGroundColor;
uniform vec3 uSunDir;
uniform vec4 uAtmoParams;
uniform int uUseAtmoSky;
uniform int uTonemapActive;

#include "atmo_sky_common.glsl"

float unpackDepth(vec4 c)
{
	return c.r + c.g / 255.0 + c.b / (255.0 * 255.0);
}

vec3 unpackNormal(vec4 c)
{
	return normalize(c.rgb * 2.0 - 1.0);
}

float transformDepth(float depth)
{
	return (uFar - (uNear * uFar) / (depth * (uFar - uNear) + uNear)) / (uFar - uNear);
}

vec3 posFromBuffer(vec2 coord, float depth)
{
	vec4 pos = uProjMatrixInv * vec4(coord.x * 2.0 - 1.0, 1.0 - coord.y * 2.0, transformDepth(depth), 1.0);
	return pos.xyz / max(abs(pos.w), 0.0001);
}

vec2 projectToScreen(vec3 viewPos)
{
	vec4 clip = uProjMatrix * vec4(viewPos, 1.0);
	vec2 uv = (clip.xy / max(0.0001, clip.w)) * 0.5 + 0.5;
	uv.y = 1.0 - uv.y;
	return uv;
}

float ignSsr(vec2 px)
{
	return fract(52.9829189 * fract(dot(px, vec2(0.06711056, 0.00583715))));
}

vec3 sampleRoughReflection(vec2 hitUV, float hitDepth, float roughness, float rotAngle)
{
	vec3 center = texture2D(/* lod0 */gm_BaseTexture, hitUV).rgb;
	float blurPx = roughness * roughness * 8.0;
	if (blurPx < 0.35)
		return center;
	
	vec2 texel = 1.0 / max(uScreenSize, vec2(1.0, 1.0));
	vec3 accum = center * 2.0;
	float wSum = 2.0;
	for (int t = 0; t < 4; t++)
	{
		float ang = rotAngle + float(t) * 1.57079633;
		vec2 offUV = clamp(hitUV + vec2(cos(ang), sin(ang)) * (blurPx * texel), vec2(0.002), vec2(0.998));
		vec4 sD = texture2D(/* lod0 */uDepthBuffer, offUV);
		if (sD.a >= 0.99)
		{
			float sd = unpackDepth(sD);
			// Depth-aware tap weight so foreground occluders don't bleed into glossy reflections
			float relD = abs(sd - hitDepth) / max(max(sd, hitDepth), 0.0005);
			float w = exp(-relD * 22.0);
			accum += texture2D(/* lod0 */gm_BaseTexture, offUV).rgb * w;
			wSum += w;
		}
	}
	return accum / max(wSum, 0.001);
}

void main()
{
	vec4 depthTex = texture2D(/* lod0 */uDepthBuffer, vTexCoord);
	if (depthTex.a < 0.99)
	{
		gl_FragColor = vec4(0.0);
		return;
	}
	
	vec4 matTex = texture2D(/* lod0 */uMaterialBuffer, vTexCoord);
	float reflectivity = clamp(matTex.g, 0.0, 1.0);
	float isWater = matTex.b;
	
	if (uWaterOnly > 0 && isWater < 0.5)
	{
		gl_FragColor = vec4(0.0);
		return;
	}
	if (reflectivity < 0.04)
	{
		gl_FragColor = vec4(0.0);
		return;
	}
	
	float originDepth = unpackDepth(depthTex);
	vec3 origin = posFromBuffer(vTexCoord, originDepth);
	vec3 N = unpackNormal(texture2D(/* lod0 */uNormalBuffer, vTexCoord));
	vec3 V = normalize(-origin);
	vec3 R = normalize(reflect(-V, N));
	
	float roughness = (isWater > 0.5) ? 0.04 : clamp(1.0 - reflectivity, 0.04, 0.96);
	
	// World-space reflection vector for true Z-up sky & sun fallback (never tilts with camera!)
	vec4 rw4 = uViewMatrixInv * vec4(R, 0.0);
	vec3 Rw = normalize(rw4.xyz);
	
	// Physically-based Schlick Fresnel scaled by surface reflectivity & user Fresnel control
	float ndotv = clamp(dot(N, V), 0.0, 1.0);
	float baseF0 = (isWater > 0.5) ? 0.02 : mix(0.04, 0.72, clamp((reflectivity - 0.25) / 0.75, 0.0, 1.0));
	float schlick = baseF0 + (1.0 - baseF0) * pow(1.0 - ndotv, 5.0);
	float fresnel = clamp(mix(baseF0 * 1.4 + 0.12, schlick * 1.35, clamp(uFresnel, 0.0, 2.0)), 0.0, 1.0);
	
	int maxSteps = clamp(uSteps, 8, MAXSTEPS);
	float stepLen = uMaxDist / float(maxSteps);
	vec2 pxCoord = vTexCoord * max(uScreenSize, vec2(1.0, 1.0));
	float jit = ignSsr(pxCoord);
	float blurRot = ignSsr(pxCoord + vec2(29.0, 13.0)) * 6.2831853;
	
	// Sky reflection fallback: synced with Physically-Based Atmospheric Sky when active
	vec3 skyFallback;
	if (uUseAtmoSky > 0)
	{
		int drawDisc = (roughness < 0.24) ? 1 : 0;
		vec3 sharpSky = evalPhysicalAtmosphere(Rw, uSunDir, uAtmoParams.x, uAtmoParams.y, uAtmoParams.z, uAtmoParams.w, uSkyColor.rgb, uHorizonColor.rgb, uGroundColor.rgb, drawDisc, uTonemapActive);
		if (roughness > 0.18)
		{
			vec3 softDir = normalize(mix(Rw, vec3(0.0, 0.0, (Rw.z >= 0.0) ? 0.55 : -0.35), clamp(roughness * 0.65, 0.0, 0.65)));
			vec3 softSky = evalPhysicalAtmosphere(softDir, uSunDir, uAtmoParams.x, uAtmoParams.y, uAtmoParams.z, uAtmoParams.w, uSkyColor.rgb, uHorizonColor.rgb, uGroundColor.rgb, 0, uTonemapActive);
			skyFallback = mix(sharpSky, softSky, smoothstep(0.18, 0.85, roughness));
		}
		else
			skyFallback = sharpSky;
	}
	else
	{
		float skyUp = clamp(Rw.z, 0.0, 1.0);
		skyFallback = mix(uHorizonColor.rgb, uSkyColor.rgb, pow(skyUp, 0.65));
		float sunDay = smoothstep(-0.08, 0.22, uSunDir.z);
		float cosSun = max(0.0, dot(Rw, normalize(uSunDir)));
		float sunSpecPow = mix(180.0, 12.0, roughness);
		skyFallback += vec3(1.0, 0.95, 0.86) * pow(cosSun, sunSpecPow) * mix(1.4, 0.18, roughness) * sunDay;
		if (Rw.z < 0.0)
			skyFallback *= mix(1.0, 0.45, smoothstep(0.0, -0.35, Rw.z));
	}
	
	vec3 hitColor = skyFallback;
	float hitAlpha = (isWater > 0.5) ? 0.48 : (0.18 * reflectivity * (1.0 - roughness * 0.6));
	
	// Distance-adaptive bias prevents shoreline detachment up close and speckles far away
	float startBias = clamp(origin.z * 0.0038, 0.06, 0.65);
	vec3 rayPos = origin + N * startBias + R * (stepLen * 0.35 * jit);
	vec3 prevPos = origin + N * startBias;
	
	for (int i = 0; i < MAXSTEPS; i++)
	{
		if (i >= maxSteps)
			break;
		
		float stride = stepLen * (0.35 + 1.30 * (float(i) / float(maxSteps)));
		prevPos = rayPos;
		rayPos += R * stride;
		
		if (rayPos.z <= uNear || rayPos.z >= uFar)
			break;
		
		vec2 sampleUV = projectToScreen(rayPos);
		if (sampleUV.x < 0.0 || sampleUV.x > 1.0 || sampleUV.y < 0.0 || sampleUV.y > 1.0)
			break;
		
		vec4 sDepthTex = texture2D(/* lod0 */uDepthBuffer, sampleUV);
		if (sDepthTex.a < 0.99)
			continue;
		
		float sceneZ = posFromBuffer(sampleUV, unpackDepth(sDepthTex)).z;
		float diff = rayPos.z - sceneZ;
		
		if (diff > 0.0 && diff < uThickness + stride * 1.5)
		{
			// 5-step binary search refinement for crisp water/mirror edges
			vec3 lo = prevPos;
			vec3 hi = rayPos;
			for (int b = 0; b < 5; b++)
			{
				vec3 mid = 0.5 * (lo + hi);
				vec2 mUV = projectToScreen(mid);
				vec4 mD = texture2D(/* lod0 */uDepthBuffer, clamp(mUV, vec2(0.001), vec2(0.999)));
				if (mD.a >= 0.99)
				{
					float mZ = posFromBuffer(mUV, unpackDepth(mD)).z;
					if (mid.z > mZ)
						hi = mid;
					else
						lo = mid;
				}
				else
					lo = mid;
			}
			vec2 finalUV = projectToScreen(hi);
			if (finalUV.x >= 0.0 && finalUV.x <= 1.0 && finalUV.y >= 0.0 && finalUV.y <= 1.0)
			{
				vec4 fDepthTex = texture2D(/* lod0 */uDepthBuffer, finalUV);
				float fDepth = (fDepthTex.a >= 0.99) ? unpackDepth(fDepthTex) : originDepth;
				vec3 hitN = unpackNormal(texture2D(/* lod0 */uNormalBuffer, finalUV));
				// Reject stretched back-faces of thin walls
				float hitFacing = smoothstep(-0.45, 0.15, dot(hitN, -R));
				vec2 edge = smoothstep(vec2(0.0), vec2(0.08), finalUV) * (vec2(1.0, 1.0) - smoothstep(vec2(0.92), vec2(1.0), finalUV));
				float edgeFade = edge.x * edge.y;
				float distFade = 1.0 - clamp(float(i) / float(maxSteps), 0.0, 1.0);
				float rayBackFade = smoothstep(-0.40, 0.20, R.z);
				float conf = edgeFade * clamp(distFade * 1.35, 0.0, 1.0) * (0.55 + 0.45 * rayBackFade) * (0.25 + 0.75 * hitFacing);
				vec3 sampled = sampleRoughReflection(finalUV, fDepth, roughness, blurRot);
				hitColor = mix(hitColor, sampled, conf);
				hitAlpha = max(hitAlpha, conf);
			}
			break;
		}
	}
	
	float roughFade = (isWater > 0.5) ? 1.0 : clamp(1.0 - roughness * 0.55, 0.25, 1.0);
	float blendAmt = clamp(reflectivity * fresnel * uStrength * hitAlpha * roughFade, 0.0, 0.94);
	gl_FragColor = vec4(max(hitColor, vec3(0.0)), blendAmt);
}
