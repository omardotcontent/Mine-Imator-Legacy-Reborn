varying vec2 vTexCoord;

uniform sampler2D uDepthBuffer;
uniform sampler2D uNormalBuffer;
uniform sampler2D uBrightnessBuffer;
uniform sampler2D uNoiseBuffer;

uniform float uNear;
uniform float uFar;

uniform mat4 uProjMatrix;
uniform mat4 uProjMatrixInv;

uniform vec2 uScreenSize;

uniform vec3 uKernel[64];
uniform int uSamples;
uniform float uRadius;
uniform float uPower;
uniform float uBias;
uniform vec4 uColor;
uniform int uGtaoEnable;
uniform float uAoMultiBounce;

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
	return pos.xyz / pos.w;
}

float ignSsao(vec2 px)
{
	return fract(52.9829189 * fract(dot(px, vec2(0.06711056, 0.00583715))));
}

float traceHorizon(vec2 dirUV, float radPx, vec3 origin, vec3 normal, float searchRad, int steps, float jit, float minElev)
{
	float maxElev = minElev;
	float horizonAO = 0.0;
	for (int s = 0; s < 5; s++)
	{
		if (s >= steps)
			break;
		
		float fracStep = (float(s) + 0.25 + 0.75 * jit) / float(steps);
		float stepScale = mix(0.08, 1.0, fracStep * fracStep);
		vec2 sampleUV = vTexCoord + dirUV * (stepScale * radPx);
		if (sampleUV.x < 0.001 || sampleUV.x > 0.999 || sampleUV.y < 0.001 || sampleUV.y > 0.999)
			break;
		
		vec4 sDepthTex = texture2D(/* lod0 */uDepthBuffer, sampleUV);
		if (sDepthTex.a < 0.99)
			continue;
		
		vec3 sPos = posFromBuffer(sampleUV, unpackDepth(sDepthTex));
		vec3 delta = sPos - origin;
		float distSq = dot(delta, delta);
		if (distSq > 0.0001)
		{
			float invDist = 1.0 / sqrt(distSq);
			float elev = clamp(dot(normal, delta * invDist), 0.0, 1.0);
			if (elev > maxElev)
			{
				float falloff = clamp(1.0 - distSq / max(searchRad * searchRad, 0.001), 0.0, 1.0);
				float sBr = texture2D(/* lod0 */uBrightnessBuffer, sampleUV).r;
				horizonAO += (elev - maxElev) * falloff * (0.35 + 0.65 * sBr);
				maxElev = mix(maxElev, elev, falloff);
			}
		}
	}
	return horizonAO;
}

float traceGtaoHorizon(vec2 dirUV, float radPx, vec3 origin, vec3 viewDir, float searchRad, int steps, float jit)
{
	float maxCos = -1.0;
	for (int s = 0; s < 6; s++)
	{
		if (s >= steps)
			break;
		
		float fracStep = (float(s) + 0.2 + 0.8 * jit) / float(steps);
		float stepScale = mix(0.05, 1.0, fracStep * fracStep);
		vec2 sampleUV = vTexCoord + dirUV * (stepScale * radPx);
		if (sampleUV.x < 0.001 || sampleUV.x > 0.999 || sampleUV.y < 0.001 || sampleUV.y > 0.999)
			break;
		
		vec4 sDepthTex = texture2D(/* lod0 */uDepthBuffer, sampleUV);
		if (sDepthTex.a < 0.99)
			continue;
		
		vec3 sPos = posFromBuffer(sampleUV, unpackDepth(sDepthTex));
		vec3 delta = sPos - origin;
		float distSq = dot(delta, delta);
		if (distSq > 0.0001)
		{
			float dist = sqrt(distSq);
			float horizCos = clamp(dot(delta / dist, viewDir), -1.0, 1.0);
			// Jiménez 2016 smooth distance falloff (full strength up to 0.55*R, smoothly fades to 1.0*R, rejects distant halos)
			float normD = dist / max(searchRad, 0.01);
			float falloff = clamp(1.0 - smoothstep(0.55, 1.15, normD), 0.0, 1.0);
			// Thin-object thickness heuristic: very distant foreground silhouettes attenuate smoothly
			float thickAtten = 1.0 / (1.0 + max(0.0, normD - 0.85) * 2.5);
			float weightedCos = mix(-1.0, horizCos, falloff * thickAtten);
			maxCos = max(maxCos, weightedCos);
		}
	}
	return acos(clamp(maxCos, -1.0, 1.0));
}

float gtaoIntegrateArc(float h1, float h2, float nAngle)
{
	float cosN = cos(nAngle);
	float sinN = sin(nAngle);
	float a1 = -cos(2.0 * h1 - nAngle) + cosN + 2.0 * h1 * sinN;
	float a2 = -cos(2.0 * h2 - nAngle) + cosN + 2.0 * h2 * sinN;
	return 0.25 * (a1 + a2);
}

void main()
{
	vec4 depthTex = texture2D(uDepthBuffer, vTexCoord);
	if (depthTex.a < 1.0)
		discard;
	
	float centerBr = texture2D(uBrightnessBuffer, vTexCoord).r;
	if (centerBr <= 0.001)
	{
		gl_FragColor = vec4(1.0);
		return;
	}
	
	float originDepth = unpackDepth(depthTex);
	vec3 origin = posFromBuffer(vTexCoord, originDepth);
	vec3 normal = unpackNormal(texture2D(uNormalBuffer, vTexCoord));
	
	float searchRad = max(0.5, uRadius * (1.0 - originDepth * 0.5));
	vec4 radClip = uProjMatrix * vec4(origin + vec3(searchRad, 0.0, 0.0), 1.0);
	vec2 radUV = (radClip.xy / max(0.0001, radClip.w)) * 0.5 + 0.5;
	radUV.y = 1.0 - radUV.y;
	float rawPx = length((radUV - vTexCoord) * max(uScreenSize, vec2(1.0, 1.0)));
	float radPx = clamp(rawPx, 4.0, min(uScreenSize.x, uScreenSize.y) * 0.16);
	
	vec2 pxCoord = vTexCoord * max(uScreenSize, vec2(1.0, 1.0));
	float rot = ignSsao(pxCoord) * 0.78539816;
	float jit = ignSsao(pxCoord + vec2(37.0, 17.0));
	
	vec2 texelSize = 1.0 / max(uScreenSize, vec2(1.0, 1.0));
	int stepsPerDir = clamp(uSamples / 8, 2, 5);
	float minElev = sin(clamp(uBias * 0.65 + 0.06, 0.03, 0.45));
	
	float occlusion = 0.0;
	if (uGtaoEnable > 0)
	{
		// Jiménez et al. 2016 Ground-Truth Ambient Occlusion (GTAO)
		vec3 viewDir = normalize(-origin);
		float visSum = 0.0;
		float halfPi = 1.57079633;
		float biasAngle = clamp(uBias * 0.12, 0.0, 0.35);
		int gtaoSteps = clamp(uSamples / 6, 3, 6);
		for (int d = 0; d < 4; d++)
		{
			float ang = rot + float(d) * 0.78539816;
			vec2 screenDir = vec2(cos(ang), sin(ang));
			vec2 dirUV = screenDir * texelSize;
			float sliceJit = fract(jit + float(d) * 0.381966);
			
			// Project normal onto the slice plane defined by viewDir and screenDir
			vec3 sliceDir = vec3(screenDir.x, -screenDir.y, 0.0);
			vec3 orthoDir = sliceDir - dot(sliceDir, viewDir) * viewDir;
			vec3 axisVec = normalize(cross(orthoDir, viewDir));
			vec3 projN = normal - axisVec * dot(normal, axisVec);
			float projLen = max(length(projN), 0.0001);
			vec3 projNDir = projN / projLen;
			float cosN = clamp(dot(projNDir, viewDir), -1.0, 1.0);
			float sgnN = (dot(orthoDir, projNDir) >= 0.0) ? 1.0 : -1.0;
			float nAngle = sgnN * acos(cosN);
			
			float hPos = traceGtaoHorizon( dirUV, radPx, origin, viewDir, searchRad, gtaoSteps, sliceJit);
			float hNeg = traceGtaoHorizon(-dirUV, radPx, origin, viewDir, searchRad, gtaoSteps, fract(sliceJit + 0.5));
			
			// Clamp horizons to the hemisphere of the projected normal
			float h1 = nAngle + min(hPos - nAngle, halfPi - biasAngle);
			float h2 = nAngle + max(-hNeg - nAngle, -halfPi + biasAngle);
			h1 = clamp(h1, -halfPi, halfPi);
			h2 = clamp(h2, -halfPi, halfPi);
			
			visSum += projLen * gtaoIntegrateArc(h2, h1, nAngle);
		}
		float visibility = clamp(visSum * 0.25, 0.0, 1.0);
		visibility = pow(visibility, max(uPower, 0.1));
		// Multi-bounce AO approximation (Jiménez cubic interreflection lift)
		float mb = clamp(uAoMultiBounce, 0.0, 1.0);
		if (mb > 0.001)
		{
			float rho = 0.65;
			float a = 2.0404 * rho - 0.3324;
			float b = -4.7951 * rho + 0.6417;
			float c = 2.7552 * rho + 0.6903;
			float multiVis = clamp(visibility * ((visibility * a + b) * visibility + c), 0.0, 1.0);
			visibility = mix(visibility, multiVis, mb);
		}
		occlusion = clamp((1.0 - visibility) * centerBr, 0.0, 1.0);
	}
	else
	{
		for (int d = 0; d < 4; d++)
		{
			float ang = rot + float(d) * 0.78539816;
			vec2 dirUV = vec2(cos(ang), sin(ang)) * texelSize;
			float sliceJit = fract(jit + float(d) * 0.381966);
			occlusion += traceHorizon( dirUV, radPx, origin, normal, searchRad, stepsPerDir, sliceJit, minElev);
			occlusion += traceHorizon(-dirUV, radPx, origin, normal, searchRad, stepsPerDir, fract(sliceJit + 0.5), minElev);
		}
		occlusion /= 8.0;
		
		occlusion = 1.0 - pow(clamp(1.0 - occlusion * 1.45, 0.0, 1.0), max(uPower, 0.1));
		float mb = clamp(uAoMultiBounce, 0.0, 1.0);
		if (mb > 0.001)
		{
			float vis = clamp(1.0 - occlusion, 0.0, 1.0);
			float rho = 0.65;
			float a = 2.0404 * rho - 0.3324;
			float b = -4.7951 * rho + 0.6417;
			float c = 2.7552 * rho + 0.6903;
			float multiVis = clamp(vis * ((vis * a + b) * vis + c), 0.0, 1.0);
			occlusion = 1.0 - mix(vis, multiVis, mb);
		}
		occlusion = clamp(occlusion * centerBr, 0.0, 1.0);
	}
	
	gl_FragColor = mix(vec4(1.0), uColor, occlusion);
}
