uniform sampler2D uCloudTexture; // static
uniform float uCloudTileSize; // static
uniform float uCloudOffset; // static
uniform float uCloudHeight; // static
uniform float uCloudThickness; // static
uniform vec4 uCloudVolShape; // static (style, density, coverage, anvil)
uniform vec4 uCloudVolProfile; // static (bottomSoft, topSoft, edgeSoft, evoPhase)
uniform vec4 uCloudVolNoise; // static (noiseScale, detailStrength, smoothTex, unused)

vec2 skyCloudHash32(vec3 p)
{
	p = fract(p * vec3(0.1031, 0.1030, 0.0973));
	p += dot(p, p.yxz + 33.33);
	return fract((p.xx + p.yz) * p.zy);
}

float skyCloudNoiseVal(vec3 cell, float evo)
{
	if (abs(evo) < 0.0001)
	{
		cell = fract(cell * vec3(0.1031, 0.1030, 0.0973));
		cell += dot(cell, cell.yxz + 33.33);
		return fract((cell.x + cell.y) * cell.z);
	}
	vec2 h = skyCloudHash32(cell);
	return 0.5 + 0.5 * sin(h.x * 6.2831853 + evo * (0.65 + 0.7 * h.y));
}

float skyCloudNoise3(vec3 p, float evo)
{
	vec3 i = floor(p);
	vec3 f = fract(p);
	vec3 u = f * f * (3.0 - 2.0 * f);

	float n000 = skyCloudNoiseVal(i + vec3(0.0, 0.0, 0.0), evo);
	float n100 = skyCloudNoiseVal(i + vec3(1.0, 0.0, 0.0), evo);
	float n010 = skyCloudNoiseVal(i + vec3(0.0, 1.0, 0.0), evo);
	float n110 = skyCloudNoiseVal(i + vec3(1.0, 1.0, 0.0), evo);
	float n001 = skyCloudNoiseVal(i + vec3(0.0, 0.0, 1.0), evo);
	float n101 = skyCloudNoiseVal(i + vec3(1.0, 0.0, 1.0), evo);
	float n011 = skyCloudNoiseVal(i + vec3(0.0, 1.0, 1.0), evo);
	float n111 = skyCloudNoiseVal(i + vec3(1.0, 1.0, 1.0), evo);

	float nx00 = mix(n000, n100, u.x);
	float nx10 = mix(n010, n110, u.x);
	float nx01 = mix(n001, n101, u.x);
	float nx11 = mix(n011, n111, u.x);
	return mix(mix(nx00, nx10, u.y), mix(nx01, nx11, u.y), u.z);
}

float skyCloudFbm3(vec3 p, float evo)
{
	float v = 0.0;
	float amp = 0.55;
	for (int k = 0; k < 3; k++)
	{
		v += amp * skyCloudNoise3(p, evo * (1.0 + float(k) * 0.35));
		p = p * 2.07 + vec3(13.7, 7.3, 19.1);
		amp *= 0.5;
	}
	return clamp((v - 0.24) * 1.9, 0.0, 1.0);
}

vec4 skyCloudTexel(vec2 worldXY)
{
	if (uCloudVolShape.x >= 0.5)
		return vec4(1.0, 1.0, 1.0, 1.0);

	vec2 uv = fract((worldXY + vec2(0.0, uCloudOffset)) / uCloudTileSize);
	return texture2D(/* lod0 */uCloudTexture, uv);
}

float skyCloudDensity(vec3 worldPos, float coverage)
{
	bool isProc = uCloudVolShape.x >= 0.5;
	float densMult = max(0.0, uCloudVolShape.y);
	float covTarget = clamp(uCloudVolShape.z, 0.0, 1.0);
	if (densMult <= 0.0001 || (isProc ? (covTarget <= 0.001) : (coverage <= 0.001)))
		return 0.0;

	float h = clamp((worldPos.z - uCloudHeight) / max(1.0, uCloudThickness), 0.0, 1.0);
	float bSoft = max(0.01, uCloudVolProfile.x);
	float tSoft = max(0.01, uCloudVolProfile.y);
	float profile = smoothstep(0.0, bSoft, h) * (1.0 - smoothstep(1.0 - tSoft, 1.0, h));
	if (profile <= 0.0001)
		return 0.0;

	if (!isProc)
		return coverage * profile * densMult * (4.2 / max(1.0, uCloudThickness));

	float anvilAmt = clamp(uCloudVolShape.w, 0.0, 1.0);
	float edgeSoft = clamp(uCloudVolProfile.z, 0.0, 1.0);
	float evo = uCloudVolProfile.w;

	// Upper cumulus anvil mushroom expansion controlled by anvilAmt
	float anvilZone = smoothstep(0.50, 0.82, h) * (1.0 - smoothstep(0.84, 1.0, h));
	float nScale = max(0.1, uCloudVolNoise.x);
	float dStrength = clamp(uCloudVolNoise.y, 0.0, 1.0);

	vec2 drifted = worldPos.xy + vec2(0.0, uCloudOffset);
	vec3 pMacro = vec3(drifted * (0.00075 * nScale), h * 1.45);
	float macroFbm = skyCloudFbm3(pMacro, evo * 0.65);

	// Billowy + wispy detail modulation controlled by detailStrength & noiseScale
	vec3 detailCoord = vec3(drifted * (0.0032 * nScale), h * 4.5);
	float billow = 1.0 - abs(skyCloudNoise3(detailCoord, evo * 1.35) * 2.0 - 1.0);
	float wisp = skyCloudNoise3(detailCoord * 2.15 + vec3(4.1, -2.7, 8.3), evo * 1.8);
	float detMod = mix(1.0, 0.55 + 0.55 * billow + 0.35 * wisp, dStrength);

	// Pure Procedural 3D Volumetric Clouds
	float thresh = 1.0 - covTarget;
	float softW = mix(0.08, 0.44, edgeSoft);
	float fieldVal = macroFbm + anvilAmt * anvilZone * 0.28 + (billow - 0.5) * dStrength * 0.22;
	float shapeMask = smoothstep(thresh - softW * 0.5, thresh + softW * 0.5, fieldVal);

	float density = shapeMask * detMod * profile * densMult;
	return density * (4.2 / max(1.0, uCloudThickness));
}

bool skyCloudRayInterval(vec3 origin, vec3 direction, float limit, out float start, out float end)
{
	float top = uCloudHeight + uCloudThickness;
	if (abs(direction.z) < 0.00001)
	{
		start = 0.0;
		end = limit;
		return limit > 0.0 && origin.z >= uCloudHeight && origin.z < top;
	}

	float a = (uCloudHeight - origin.z) / direction.z;
	float b = (top - origin.z) / direction.z;
	start = max(0.0, min(a, b));
	end = min(limit, max(a, b));
	return end > start;
}

float skyCloudSunTransmission(vec3 position, vec3 sunDirection, int steps, float softness)
{
	float start, end;
	if (sunDirection.z <= 0.05 || !skyCloudRayInterval(position, sunDirection, 1.0e8, start, end))
		return 1.0;

	float stepLength = (end - start) / float(steps);
	float opticalDepth = 0.0;
	for (int i = 0; i < 8; i++)
	{
		if (i >= steps)
			break;
		float distance = start + (float(i) + 0.5) * stepLength;
		vec3 samplePos = position + sunDirection * distance;
		// Vary the offsets across the layer to soften projected shadows at the edges.
		if (softness > 0.0)
		{
			float angle = float(i) * 2.399963;
			samplePos.xy += vec2(cos(angle), sin(angle)) * softness * sqrt((float(i) + 0.5) / float(steps));
		}
		float texCov = (uCloudVolShape.x >= 0.5) ? 1.0 : skyCloudTexel(samplePos.xy).a;
		opticalDepth += skyCloudDensity(samplePos, texCov) * stepLength;
	}
	return exp(-opticalDepth);
}
