#define MAXLIGHTS 16
#define MAXSTEPS 64

varying vec2 vTexCoord;

uniform sampler2D uDepthBuffer;
uniform sampler2D uSunDepthBuffer;
uniform sampler2D uSpotDepthBuffer;
uniform sampler2D uGoboTexture;

uniform vec2 uScreenSize;
uniform float uNear;
uniform float uFar;
uniform mat4 uProjMatrixInv;

uniform int uLightCount;
uniform int uSteps;
uniform float uIntensity;
uniform float uSpotDensity;
uniform float uPointRadius;
uniform float uTime;
uniform mat4 uViewMatrixInv;
uniform vec4 uVolumeAmbient;

uniform int uSunShadowEnable;
uniform float uSunShadowTexel;
uniform mat4 uSunLightMatrix;
uniform float uSunLightNear;
uniform float uSunLightFar;
uniform vec3 uSunLightDir;
uniform vec4 uSunLightColor;

uniform int uSpotShadowEnable;
uniform int uSpotShadowIndex;
uniform mat4 uSpotLightMatrix;
uniform float uSpotLightNear;
uniform float uSpotLightFar;
uniform float uSpotShadowTexel;
uniform int uGoboMode;
uniform float uGoboScale;
uniform float uGoboAngle;
uniform float uGoboTime;
uniform vec4 uVolumeWind;

uniform vec4 uLightData[64];
uniform vec4 uVolumeXform[64];

#include "volume_medium.glsl"

float unpackDepth(vec4 c)
{
	if (c.a < 0.99)
		return 1.0;
	return c.r + c.g / 255.0 + c.b / (255.0 * 255.0);
}

float unpackSunDepth(vec4 c)
{
	return c.r + c.g / 255.0 + c.b / (255.0 * 255.0);
}

float transformDepth(float depth)
{
	return (uFar - (uNear * uFar) / (depth * (uFar - uNear) + uNear)) / (uFar - uNear);
}

vec3 posFromBuffer(vec2 coord, float depth)
{
	vec4 pos = uProjMatrixInv * vec4(coord.x * 2.0 - 1.0, 1.0 - coord.y * 2.0, transformDepth(depth), 1.0);
	return pos.xyz / pos.w;
}

float screenJitter(vec2 px)
{
	return fract(52.9829189 * fract(dot(px, vec2(0.06711056, 0.00583715))));
}

float volHgPhase(float cosTheta, float g)
{
	float g2 = g * g;
	float denom = max(0.05, 1.0 + g2 - 2.0 * g * cosTheta);
	return (1.0 - g2) / (denom * sqrt(denom));
}

vec2 rotTap2D(vec2 v, float cs, float sn)
{
	return vec2(v.x * cs - v.y * sn, v.x * sn + v.y * cs);
}

float evalSunVisibility(vec3 worldP, float rotAng)
{
	if (uSunShadowEnable < 1)
		return 1.0;
	vec4 sunSc = uSunLightMatrix * vec4(worldP, 1.0);
	if (sunSc.w <= 0.001 || sunSc.z <= uSunLightNear || sunSc.z >= uSunLightFar)
		return 1.0;
	vec2 sunUV = (vec2(sunSc.x, -sunSc.y) / max(0.0001, sunSc.w) + 1.0) * 0.5;
	if (sunUV.x <= 0.0 || sunUV.x >= 1.0 || sunUV.y <= 0.0 || sunUV.y >= 1.0)
		return 1.0;
	float r = max(uSunShadowTexel, 0.0002) * 0.85;
	float cs = cos(rotAng);
	float sn = sin(rotAng);
	float rangeZ = uSunLightFar - uSunLightNear;
	float cmpZ = sunSc.z - 4.0;
	float d0 = uSunLightNear + unpackSunDepth(texture2D(/* lod0 */uSunDepthBuffer, clamp(sunUV + rotTap2D(vec2(-r, -0.5 * r), cs, sn), vec2(0.0), vec2(1.0)))) * rangeZ;
	float d1 = uSunLightNear + unpackSunDepth(texture2D(/* lod0 */uSunDepthBuffer, clamp(sunUV + rotTap2D(vec2( 0.5 * r, -r), cs, sn), vec2(0.0), vec2(1.0)))) * rangeZ;
	float d2 = uSunLightNear + unpackSunDepth(texture2D(/* lod0 */uSunDepthBuffer, clamp(sunUV + rotTap2D(vec2( r,  0.5 * r), cs, sn), vec2(0.0), vec2(1.0)))) * rangeZ;
	float d3 = uSunLightNear + unpackSunDepth(texture2D(/* lod0 */uSunDepthBuffer, clamp(sunUV + rotTap2D(vec2(-0.5 * r,  r), cs, sn), vec2(0.0), vec2(1.0)))) * rangeZ;
	float vis = 0.0;
	vis += (cmpZ <= d0) ? 0.25 : 0.0;
	vis += (cmpZ <= d1) ? 0.25 : 0.0;
	vis += (cmpZ <= d2) ? 0.25 : 0.0;
	vis += (cmpZ <= d3) ? 0.25 : 0.0;
	return vis;
}

float evalSpotVisibility(vec3 worldP, float rotAng)
{
	if (uSpotShadowEnable < 1)
		return 1.0;
	vec4 spSc = uSpotLightMatrix * vec4(worldP, 1.0);
	if (spSc.w <= 0.001 || spSc.z <= uSpotLightNear || spSc.z >= uSpotLightFar)
		return 1.0;
	vec2 spUV = (vec2(spSc.x, -spSc.y) / max(0.0001, spSc.w) + 1.0) * 0.5;
	if (spUV.x <= 0.0 || spUV.x >= 1.0 || spUV.y <= 0.0 || spUV.y >= 1.0)
		return 1.0;
	float r = max(uSpotShadowTexel, 0.0002) * 0.85;
	float cs = cos(rotAng);
	float sn = sin(rotAng);
	float rangeZ = max(0.0001, uSpotLightFar - uSpotLightNear);
	float cmpZ = spSc.z - 1.25;
	float d0 = uSpotLightNear + unpackSunDepth(texture2D(/* lod0 */uSpotDepthBuffer, clamp(spUV + rotTap2D(vec2(-r, -0.5 * r), cs, sn), vec2(0.0), vec2(1.0)))) * rangeZ;
	float d1 = uSpotLightNear + unpackSunDepth(texture2D(/* lod0 */uSpotDepthBuffer, clamp(spUV + rotTap2D(vec2( 0.5 * r, -r), cs, sn), vec2(0.0), vec2(1.0)))) * rangeZ;
	float d2 = uSpotLightNear + unpackSunDepth(texture2D(/* lod0 */uSpotDepthBuffer, clamp(spUV + rotTap2D(vec2( r,  0.5 * r), cs, sn), vec2(0.0), vec2(1.0)))) * rangeZ;
	float d3 = uSpotLightNear + unpackSunDepth(texture2D(/* lod0 */uSpotDepthBuffer, clamp(spUV + rotTap2D(vec2(-0.5 * r,  r), cs, sn), vec2(0.0), vec2(1.0)))) * rangeZ;
	float vis = 0.0;
	vis += (cmpZ <= d0) ? 0.25 : 0.0;
	vis += (cmpZ <= d1) ? 0.25 : 0.0;
	vis += (cmpZ <= d2) ? 0.25 : 0.0;
	vis += (cmpZ <= d3) ? 0.25 : 0.0;
	return vis;
}

float hash21VolGobo(vec2 p)
{
	p = fract(p * vec2(123.34, 456.21));
	p += dot(p, p + 45.32);
	return fract(p.x * p.y);
}

float noise2DVolGobo(vec2 p)
{
	vec2 i = floor(p);
	vec2 f = fract(p);
	f = f * f * (3.0 - 2.0 * f);
	float a = hash21VolGobo(i);
	float b = hash21VolGobo(i + vec2(1.0, 0.0));
	float c = hash21VolGobo(i + vec2(0.0, 1.0));
	float d = hash21VolGobo(i + vec2(1.0, 1.0));
	return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

vec3 evalVolSpotGobo(vec3 worldP)
{
	if (uGoboMode <= 0)
		return vec3(1.0);
	vec4 spSc = uSpotLightMatrix * vec4(worldP, 1.0);
	if (spSc.w <= 0.001)
		return vec3(1.0);
	vec2 uv = (vec2(spSc.x, -spSc.y) / max(0.0001, spSc.w) + 1.0) * 0.5;
	if (uv.x <= 0.0 || uv.x >= 1.0 || uv.y <= 0.0 || uv.y >= 1.0)
		return vec3(0.0);
	vec2 c = (uv - 0.5) * max(0.1, uGoboScale);
	float ca = cos(uGoboAngle);
	float sa = sin(uGoboAngle);
	vec2 ruv = vec2(c.x * ca - c.y * sa, c.x * sa + c.y * ca) + 0.5;
	if (uGoboMode == 1)
	{
		float slats = smoothstep(0.28, 0.38, fract(ruv.y * 9.0)) * (1.0 - smoothstep(0.88, 0.96, fract(ruv.y * 9.0)));
		float vbar = smoothstep(0.025, 0.045, abs(ruv.x - 0.5));
		float frame = smoothstep(0.02, 0.05, ruv.x) * smoothstep(0.02, 0.05, 1.0 - ruv.x) * smoothstep(0.02, 0.05, ruv.y) * smoothstep(0.02, 0.05, 1.0 - ruv.y);
		return vec3(slats * vbar * frame);
	}
	else if (uGoboMode == 2)
	{
		vec2 w1 = vec2(sin(uGoboTime * 0.8), cos(uGoboTime * 0.6)) * 0.18;
		vec2 w2 = vec2(cos(uGoboTime * 1.1), sin(uGoboTime * 0.9)) * 0.12;
		float n = noise2DVolGobo(ruv * 5.0 + w1) * 0.6 + noise2DVolGobo(ruv * 11.0 - w2) * 0.4;
		return vec3(smoothstep(0.38, 0.62, n));
	}
	else if (uGoboMode == 3)
	{
		vec2 p1 = ruv * 6.0 + vec2(uGoboTime * 0.4, uGoboTime * 0.3);
		vec2 p2 = ruv * 6.5 - vec2(uGoboTime * 0.35, -uGoboTime * 0.45);
		float c1 = abs(noise2DVolGobo(p1) - 0.5);
		float c2 = abs(noise2DVolGobo(p2) - 0.5);
		float caust = pow(clamp(1.0 - min(c1, c2) * 3.2, 0.0, 1.0), 2.2);
		return vec3(0.25 + caust * 1.35);
	}
	else if (uGoboMode == 4)
	{
		vec2 cell = fract(ruv * 4.0);
		vec2 cid = floor(ruv * 4.0);
		float lead = smoothstep(0.04, 0.09, cell.x) * smoothstep(0.04, 0.09, 1.0 - cell.x) * smoothstep(0.04, 0.09, cell.y) * smoothstep(0.04, 0.09, 1.0 - cell.y);
		float h = hash21VolGobo(cid);
		vec3 paneCol = 0.55 + 0.45 * cos(6.2831853 * (h + vec3(0.0, 0.33, 0.67)));
		return paneCol * lead;
	}
	else if (uGoboMode == 5)
	{
		float d = length(ruv - 0.5) * 2.0;
		float hotspot = exp(-d * d * 3.5);
		float ring = smoothstep(0.75, 0.88, d) * (1.0 - smoothstep(0.90, 1.0, d)) * 0.45;
		return vec3(clamp(hotspot + ring, 0.0, 1.0));
	}
	else if (uGoboMode == 6)
	{
		vec4 tex = texture2D(/* lod0 */uGoboTexture, clamp(ruv, 0.0, 1.0));
		return tex.rgb * tex.a;
	}
	return vec3(1.0);
}

// Evaluate lighting scattered from all Point, Spot, and Emit lights at a sample inside a Volume
vec3 evalInVolumeLights(vec3 sampleView, vec3 worldP, vec3 rayDir, int lcount, float rotAng)
{
	vec3 scatter = vec3(0.0);
	for (int k = 0; k < MAXLIGHTS; k++)
	{
		if (k >= lcount)
			break;
		vec4 kd2 = uLightData[k * 4 + 2];
		if (kd2.w > 1.5)
			continue;

		vec4 kd0 = uLightData[k * 4];
		vec4 kd1 = uLightData[k * 4 + 1];
		vec4 kd3 = uLightData[k * 4 + 3];

		vec3 toSample = sampleView - kd0.xyz;
		float dist = length(toSample);
		float lRange = max(1.0, kd0.w);
		if (dist < lRange)
		{
			float normDist = dist / lRange;
			float fadeSize = clamp(kd3.y, 0.02, 1.0);
			float atten = 1.0 - smoothstep(1.0 - fadeSize, 1.0, normDist);
			atten *= 1.0 / (1.0 + normDist * normDist * 2.2);

			vec3 lightToSample = toSample / max(0.0001, dist);

			vec3 goboTint = vec3(1.0);
			if (kd2.w >= -0.5)
			{
				float cosOuter = kd2.w;
				float cosInner = mix(cosOuter, 0.9995, clamp(kd3.x, 0.05, 0.95));
				float cosAng = dot(lightToSample, kd2.xyz);
				float coneW = smoothstep(cosOuter, cosInner, cosAng);
				atten *= coneW;
				if (k == uSpotShadowIndex && atten > 0.0005)
				{
					if (uSpotShadowEnable > 0)
						atten *= evalSpotVisibility(worldP, rotAng);
					if (uGoboMode > 0)
						goboTint = evalVolSpotGobo(worldP);
				}
			}

			if (atten > 0.0005)
			{
				float cosTheta = clamp(dot(rayDir, -lightToSample), -1.0, 1.0);
				float phase = 0.38 + 0.62 * min(volHgPhase(cosTheta, 0.52), 4.5);
				scatter += kd1.rgb * goboTint * kd1.w * atten * phase * 2.15;
			}
		}
	}
	return scatter;
}

void main()
{
	if (uLightCount <= 0 || uIntensity <= 0.001)
	{
		gl_FragColor = vec4(0.0, 0.0, 0.0, 1.0);
		return;
	}
	
	float rawDepth = unpackDepth(texture2D(/* lod0 */uDepthBuffer, vTexCoord));
	vec3 endPos = posFromBuffer(vTexCoord, rawDepth);
	float maxRayDist = length(endPos);
	vec3 rayDir = endPos / max(0.0001, maxRayDist);
	
	int lcount = clamp(uLightCount, 0, MAXLIGHTS);
	int steps = clamp(uSteps, 8, MAXSTEPS);
	vec2 pxCoord = vTexCoord * max(uScreenSize, vec2(1.0, 1.0));
	float jitter = screenJitter(pxCoord);
	float shadowRot = screenJitter(pxCoord + vec2(37.0, 19.0)) * 6.2831853;

	vec4 vr4 = uViewMatrixInv * vec4(rayDir, 0.0);
	vec3 viewRayW = normalize(vr4.xyz);
	float sunCos = clamp(dot(viewRayW, normalize(uSunLightDir)), -1.0, 1.0);
	float sunPhase = 0.30 + 0.55 * min(volHgPhase(sunCos, 0.62), 5.0) + 0.15 * volHgPhase(sunCos, -0.20);
	
	vec3 volAccum = vec3(0.0);
	
	for (int l = 0; l < MAXLIGHTS; l++)
	{
		if (l >= lcount)
			break;
		
		vec4 d2 = uLightData[l * 4 + 2];
		float typeCode = d2.w;
		if (typeCode <= 1.5)
			continue;
		
		vec4 d1 = uLightData[l * 4 + 1];
		vec4 d3 = uLightData[l * 4 + 3];
		vec3 volCol = d1.rgb;
		float volDensity = d1.w;
		
		vec4 vx0 = uVolumeXform[l * 4];
		vec4 vx1 = uVolumeXform[l * 4 + 1];
		vec4 vx2 = uVolumeXform[l * 4 + 2];
		vec4 vx3 = uVolumeXform[l * 4 + 3];
		float shapeType = vx3.x;
		float edgeSoft = clamp(vx3.y, 0.0, 1.0);
		float noiseSoft = clamp(vx3.z, 0.0, 1.0);

		vec3 rayOrigL = vec3(vx0.w, vx1.w, vx2.w);
		vec3 rayDirL = vec3(dot(vx0.xyz, rayDir), dot(vx1.xyz, rayDir), dot(vx2.xyz, rayDir));
		vec2 bounds = volumeRayBounds(rayOrigL, rayDirL);
		float tStart = max(uNear, bounds.x);
		float tEnd = min(maxRayDist, bounds.y);
		if (tEnd > tStart)
		{
			float segLen = tEnd - tStart;
			float stepLen = segLen / float(steps);
			float noiseScale = max(0.1, d3.z) * 0.035;
			float windSpd = d3.w;
			vec3 windVel = uVolumeWind.xyz * windSpd;

			vec3 baseAmb = (typeCode > 3.5) ? max(uVolumeAmbient.rgb, vec3(0.75)) : uVolumeAmbient.rgb;
			vec3 volSum = vec3(0.0);
			float transmittance = 1.0;

			for (int s = 0; s < MAXSTEPS; s++)
			{
				if (s >= steps)
					break;
				float t = tStart + stepLen * (float(s) + jitter);
				vec3 localP = rayOrigL + rayDirL * t;
				vec3 sampleView = rayDir * t;
				vec4 wp4 = uViewMatrixInv * vec4(sampleView, 1.0);
				vec3 worldP = wp4.xyz;
				float mediumDens = volumeMediumDensity(localP, worldP * noiseScale + windVel, shapeType, typeCode, edgeSoft, noiseSoft) * stepLen;
				if (mediumDens <= 0.0001)
					continue;

				float stepRot = shadowRot + float(s) * 2.3999632;
				vec3 lightInVol = evalInVolumeLights(sampleView, worldP, rayDir, lcount, stepRot);
				float sunVis = evalSunVisibility(worldP, stepRot);
				vec3 sunScatter = (uSunShadowEnable > 0) ? (uSunLightColor.rgb * sunVis * sunPhase * 0.55) : vec3(0.0);
				vec3 ambTerm = (uSunShadowEnable > 0) ? (baseAmb * (0.35 + 0.65 * sunVis)) : baseAmb;
				// Frostbite/Hillaire analytical energy-conserving step integration
				float densityStep = max(mediumDens * volDensity, 0.0);
				float sigmaT = densityStep * 0.45;
				float stepTrans = exp(-sigmaT);
				float integScale = (sigmaT > 0.0001) ? ((1.0 - stepTrans) / sigmaT) : 1.0;
				vec3 inScatter = volCol * (ambTerm + sunScatter + lightInVol) * densityStep;
				volSum += transmittance * inScatter * integScale;
				transmittance *= stepTrans;
				if (transmittance < 0.02)
					break;
			}
			volAccum += volSum;
		}
	}
	
	gl_FragColor = vec4(volAccum * uIntensity, 1.0);
}
