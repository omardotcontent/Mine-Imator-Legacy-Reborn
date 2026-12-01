varying vec2 vTexCoord;

uniform sampler2D uDepthBuffer; // static
uniform mat4 uProjMatrixInv; // static
uniform mat4 uViewMatrixInv; // static
uniform vec2 uDepthRange; // static
uniform vec2 uScreenSize; // static
uniform vec4 uCloudColor; // static
uniform vec3 uCloudSunDir; // static
uniform vec4 uCloudSunColor; // static
uniform int uCloudFog; // static
uniform vec2 uCloudFogRange; // static
uniform vec4 uCloudFogColor; // static
uniform int uCloudHeightFog; // static
uniform vec2 uCloudHeightFogParams; // static
uniform vec4 uCloudHeightFogColor; // static
uniform float uCloudFogScatter; // static
uniform vec4 uCloudFogScatterColor; // static
uniform int uCloudSteps; // static
uniform int uCloudLightSteps; // static
uniform vec4 uCloudVolLight; // static (sunIntensity, silverLining, silverSpread, ambient)
uniform vec4 uCloudVolLight2; // static (undersideDarkness, nightBrightness, maxDistMult, horizonFade)

#include "sky_cloud_medium.glsl"

float skyCloudHgPhase(float cosTheta, float g)
{
	float g2 = g * g;
	float denom = max(0.001, 1.0 + g2 - 2.0 * g * cosTheta);
	return (1.0 - g2) / (4.0 * 3.14159265 * pow(denom, 1.5));
}

void main()
{
	vec2 ndc = vec2(vTexCoord.x * 2.0 - 1.0, 1.0 - vTexCoord.y * 2.0);
	vec4 viewPoint = uProjMatrixInv * vec4(ndc, 0.5, 1.0);
	vec3 viewDir = normalize(viewPoint.xyz / viewPoint.w);
	vec3 origin = (uViewMatrixInv * vec4(0.0, 0.0, 0.0, 1.0)).xyz;
	vec3 direction = normalize((uViewMatrixInv * vec4(viewDir, 0.0)).xyz);

	vec4 depth = texture2D(/* lod0 */uDepthBuffer, vTexCoord);
	float viewZ = uDepthRange.y;
	if (depth.a > 0.99)
	{
		float encodedDepth = dot(depth.rgb, vec3(1.0, 1.0 / 255.0, 1.0 / 65025.0));
		float clipZ = mix(uDepthRange.x, uDepthRange.y, encodedDepth);
		viewZ = uDepthRange.x + clipZ * (1.0 - uDepthRange.x / uDepthRange.y);
	}
	float limit = min(uDepthRange.y, viewZ / max(viewDir.z, 0.0001));
	if (uCloudFog > 0)
		limit = min(limit, uCloudFogRange.y);
	float start, end;
	if (!skyCloudRayInterval(origin, direction, limit, start, end))
		discard;

	float maxSpan = max(3200.0, uCloudThickness * 40.0) * max(0.25, uCloudVolLight2.z);
	end = min(end, start + maxSpan);

	float stepLength = (end - start) / float(max(1, uCloudSteps));
	float transmission = 1.0;
	vec3 scattered = vec3(0.0);
	float daylight = smoothstep(0.05, 0.22, uCloudSunDir.z);
	float cosSun = dot(direction, uCloudSunDir);
	float hgG = mix(0.86, 0.25, clamp(uCloudVolLight.z, 0.05, 1.0));
	float hgLobe = clamp(skyCloudHgPhase(cosSun, hgG) * 1.4, 0.0, 6.0);
	float silver = hgLobe * max(0.0, uCloudVolLight.y);
	vec2 pixel = floor(vTexCoord * uScreenSize);
	float jitter = fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
	jitter = mix(0.5, jitter, smoothstep(3.0, 18.0, stepLength));
	float horizonStart = clamp(uCloudVolLight2.w, 0.20, 0.98);
	for (int i = 0; i < 96; i++)
	{
		if (i >= uCloudSteps || transmission < 0.015)
			break;
		float distance = start + (float(i) + jitter) * stepLength;
		vec3 position = origin + direction * distance;
		vec4 cloudTexel = skyCloudTexel(position.xy);
		float density = skyCloudDensity(position, cloudTexel.a);
		if (density <= 0.0)
			continue;

		float localAlpha = 1.0 - exp(-density * stepLength);
		float sunlight = 0.0;
		if (daylight > 0.0 && uCloudVolLight.x > 0.0001)
			sunlight = daylight * skyCloudSunTransmission(position, uCloudSunDir, uCloudLightSteps, 0.0);
		float height = clamp((position.z - uCloudHeight) / max(1.0, uCloudThickness), 0.0, 1.0);
		float localDetail = clamp(density * max(1.0, uCloudThickness) / (4.2 * max(0.05, cloudTexel.a) * max(0.2, uCloudVolShape.y)), 0.0, 1.0);
		float undersideMult = mix(1.0 - 0.58 * clamp(uCloudVolLight2.x, 0.0, 1.0), 1.0, smoothstep(0.0, 0.65, height));
		float powder = mix(1.0, 1.0 - exp(-density * max(1.0, uCloudThickness) * 0.65), clamp(uCloudVolLight2.x, 0.0, 1.0) * 0.35);

		vec3 baseCol = (uCloudVolShape.x >= 0.5) ? uCloudColor.rgb : (uCloudColor.rgb * cloudTexel.rgb);
		vec3 ambCol = baseCol * (0.48 + 0.24 * height + 0.14 * localDetail) * max(0.0, uCloudVolLight.w) * undersideMult;
		vec3 sunCol = baseCol * uCloudSunColor.rgb * sunlight * (0.45 + 0.42 * silver) * max(0.0, uCloudVolLight.x) * powder;
		vec3 nightCol = baseCol * (0.28 + 0.16 * height) * (1.0 - daylight) * max(0.0, uCloudVolLight2.y);
		vec3 light = ambCol + sunCol + nightCol;

		if (uCloudFog > 0 || uCloudHeightFog > 0)
		{
			float distFog = (uCloudFog > 0) ? smoothstep(uCloudFogRange.x, uCloudFogRange.y, distance) : 0.0;
			float heightMist = 0.0;
			if (uCloudHeightFog > 0)
			{
				float hFactor = exp(-max(0.0, position.z - uCloudHeightFogParams.x) / 140.0);
				float dFactor = 1.0 - exp(-distance * (uCloudHeightFogParams.y * 0.0018));
				heightMist = clamp(hFactor * dFactor, 0.0, 1.0);
			}
			float fogHalo = clamp(pow(max(0.0, cosSun), 6.0) * uCloudFogScatter, 0.0, 1.0);
			vec3 distCol = mix(uCloudFogColor.rgb, uCloudFogScatterColor.rgb, fogHalo);
			vec3 mistCol = mix(uCloudHeightFogColor.rgb, uCloudFogScatterColor.rgb, fogHalo * 0.65);
			float totalFog = clamp(1.0 - (1.0 - distFog) * (1.0 - heightMist), 0.0, 1.0);
			vec3 fogCol = (totalFog > 0.0001) ? mix(distCol, mistCol, heightMist / max(0.0001, distFog + heightMist)) : distCol;
			light = mix(light, fogCol, totalFog);
			if (uCloudFog > 0)
				localAlpha *= 1.0 - distFog;
		}
		float farFade = 1.0 - smoothstep(uDepthRange.y * horizonStart, uDepthRange.y * 0.99, distance);
		float spanFade = 1.0 - smoothstep(maxSpan * horizonStart, maxSpan, distance - start);
		localAlpha *= farFade * spanFade;
		scattered += light * transmission * localAlpha;
		transmission *= 1.0 - localAlpha;
	}
	gl_FragColor = vec4(scattered, 1.0 - transmission);
}
