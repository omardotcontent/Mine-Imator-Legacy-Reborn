/// shader_high_ssgi
/// @desc Physically-Based Screen-Space Global Illumination (Incoming Indirect Irradiance Trace)

#define MAX_SSGI_RAYS 24
#define MAX_SSGI_STEPS 24
#define GOLDEN_ANGLE 2.39996323

varying vec2 vTexCoord;

uniform sampler2D uDepthBuffer;
uniform sampler2D uNormalBuffer;
uniform sampler2D uMaterialBuffer;

uniform vec2 uScreenSize;
uniform float uNear;
uniform float uFar;
uniform mat4 uProjMatrix;
uniform mat4 uProjMatrixInv;

uniform int uRays;
uniform int uSteps;
uniform float uRadius;
uniform float uStrength;
uniform float uThickness;

float unpackDepthGi(vec4 c)
{
	return c.r + c.g / 255.0 + c.b / (255.0 * 255.0);
}

vec3 unpackNormalGi(vec4 c)
{
	return normalize(c.rgb * 2.0 - 1.0);
}

float transformDepthGi(float depth)
{
	return (uFar - (uNear * uFar) / (depth * (uFar - uNear) + uNear)) / (uFar - uNear);
}

vec3 posFromBufferGi(vec2 coord, float depth)
{
	vec4 pos = uProjMatrixInv * vec4(coord.x * 2.0 - 1.0, 1.0 - coord.y * 2.0, transformDepthGi(depth), 1.0);
	return pos.xyz / max(abs(pos.w), 0.0001);
}

vec2 projectToScreenGi(vec3 viewPos)
{
	vec4 clip = uProjMatrix * vec4(viewPos, 1.0);
	vec2 uv = (clip.xy / max(0.0001, clip.w)) * 0.5 + 0.5;
	uv.y = 1.0 - uv.y;
	return uv;
}

float ignGi(vec2 px)
{
	return fract(52.9829189 * fract(dot(px, vec2(0.06711056, 0.00583715))));
}

void main()
{
	vec4 depthTex = texture2D(/* lod0 */uDepthBuffer, vTexCoord);
	if (depthTex.a < 0.99 || uStrength <= 0.001)
	{
		gl_FragColor = vec4(0.0, 0.0, 0.0, 1.0);
		return;
	}

	vec4 matTex = texture2D(/* lod0 */uMaterialBuffer, vTexCoord);
	float brMask = matTex.r;
	float isWater = matTex.b;
	if (brMask <= 0.01 || isWater > 0.5)
	{
		gl_FragColor = vec4(0.0, 0.0, 0.0, 1.0);
		return;
	}

	float originDepth = unpackDepthGi(depthTex);
	vec3 origin = posFromBufferGi(vTexCoord, originDepth);
	vec3 N = unpackNormalGi(texture2D(/* lod0 */uNormalBuffer, vTexCoord));

	// Tangent basis around view-space normal N
	vec3 upVec = (abs(N.z) < 0.92) ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
	vec3 T = normalize(cross(upVec, N));
	vec3 B = cross(N, T);

	vec2 pxCoord = vTexCoord * max(uScreenSize, vec2(1.0, 1.0));
	float basePhi = ignGi(pxCoord) * 6.28318530;
	float stepJit = ignGi(pxCoord + vec2(19.0, 47.0));

	int numRays = clamp(uRays, 4, MAX_SSGI_RAYS);
	int numSteps = clamp(uSteps, 4, MAX_SSGI_STEPS);
	float maxRad = clamp(uRadius, 4.0, 160.0);
	float thickBase = max(2.0, uThickness);

	vec3 giAccum = vec3(0.0);

	for (int r = 0; r < MAX_SSGI_RAYS; r++)
	{
		if (r >= numRays)
			break;

		// Cosine-weighted hemisphere sampling (PDF = cosTheta / PI cancels Lambertian cosTheta / PI!)
		float uRand = (float(r) + 0.5) / float(numRays);
		float sinTheta = sqrt(clamp(uRand, 0.02, 0.98));
		float cosTheta = sqrt(max(0.0, 1.0 - sinTheta * sinTheta));
		float phi = float(r) * GOLDEN_ANGLE + basePhi;

		vec3 rayDir = normalize(T * (cos(phi) * sinTheta) + B * (sin(phi) * sinTheta) + N * cosTheta);
		float rayJitter = fract(stepJit + float(r) * 0.61803399);

		vec3 rayStart = origin + N * (0.55 + origin.z * 0.003);
		vec3 hitRadiance = vec3(0.0);

		for (int s = 0; s < MAX_SSGI_STEPS; s++)
		{
			if (s >= numSteps)
				break;

			float fracS = (float(s) + 0.2 + 0.8 * rayJitter) / float(numSteps);
			float marchDist = maxRad * (0.03 + 0.97 * fracS * fracS);
			vec3 marchPos = rayStart + rayDir * marchDist;
			if (marchPos.z <= uNear || marchPos.z >= uFar)
				break;

			vec2 sampleUV = projectToScreenGi(marchPos);
			if (sampleUV.x < 0.004 || sampleUV.x > 0.996 || sampleUV.y < 0.004 || sampleUV.y > 0.996)
				break;

			// Reject self-hits within 2.5 pixels of the origin to avoid edge glow halos
			vec2 pxDelta = (sampleUV - vTexCoord) * max(uScreenSize, vec2(1.0, 1.0));
			if (dot(pxDelta, pxDelta) < 6.25)
				continue;

			vec4 sDepthTex = texture2D(/* lod0 */uDepthBuffer, sampleUV);
			if (sDepthTex.a < 0.99)
				continue;

			vec3 scenePos = posFromBufferGi(sampleUV, unpackDepthGi(sDepthTex));
			float zDiff = marchPos.z - scenePos.z;
			float adaptiveThick = thickBase + marchDist * 0.25;

			if (zDiff > 0.20 && zDiff < adaptiveThick)
			{
				vec3 hitN = unpackNormalGi(texture2D(/* lod0 */uNormalBuffer, sampleUV));
				float facing = smoothstep(-0.25, 0.30, dot(hitN, -rayDir));
				// Smooth physical falloff with graceful fade to 0 at maxRad (no hard circular cutoff!)
				float normDist = clamp(marchDist / maxRad, 0.0, 1.0);
				float windowFade = (1.0 - normDist * normDist) * (1.0 - normDist * normDist);
				float invSq = 1.0 / (1.0 + (marchDist * marchDist) / max(maxRad * maxRad * 0.20, 4.0));
				vec2 edgeF = smoothstep(vec2(0.0), vec2(0.07), sampleUV) * (vec2(1.0) - smoothstep(vec2(0.93), vec2(1.0), sampleUV));
				float edgeWeight = edgeF.x * edgeF.y;

				vec3 litCol = max(texture2D(/* lod0 */gm_BaseTexture, sampleUV).rgb, vec3(0.0));
				float lum = dot(litCol, vec3(0.2126, 0.7152, 0.0722));
				if (lum > 4.5)
					litCol *= 4.5 / lum;

				hitRadiance = litCol * (facing * invSq * windowFade * edgeWeight);
				break;
			}
		}

		giAccum += hitRadiance;
	}

	// Output incoming indirect irradiance (multiplied by true full-res albedo in shader_high_ssgi_apply!)
	vec3 irradiance = (giAccum / float(numRays)) * (uStrength * 1.45 * brMask);
	gl_FragColor = vec4(max(irradiance, vec3(0.0)), 1.0);
}
