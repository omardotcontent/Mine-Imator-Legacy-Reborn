// Physically-Based Atmospheric Sky (Nishita / Hillaire Rayleigh + Mie + Ozone single-scattering)
// Z-up world space convention (dir.z = elevation, sunDir.z = solar elevation)

vec2 dirToEquirectUV(vec3 dir)
{
	float phi = atan(dir.y, dir.x);
	float u = phi / 6.28318530 + 0.5;
	float v = 0.5 - asin(clamp(dir.z, -1.0, 1.0)) / 3.14159265;
	return vec2(fract(u), clamp(v, 0.002, 0.998));
}

vec2 raySphereHit(vec3 ro, vec3 rd, float rad)
{
	float b = dot(ro, rd);
	float c = dot(ro, ro) - rad * rad;
	float disc = b * b - c;
	if (disc < 0.0)
		return vec2(1e9, -1e9);
	float s = sqrt(disc);
	return vec2(-b - s, -b + s);
}

vec3 atmoOpticalDepth(vec3 pos, vec3 dir, float rEarth, float rAtmo)
{
	vec2 hit = raySphereHit(pos, dir, rAtmo);
	if (hit.y <= 0.0)
		return vec3(0.0);
	float tMax = hit.y;
	float stepLen = tMax * 0.25;
	vec3 depth = vec3(0.0);
	for (int i = 0; i < 4; i++)
	{
		vec3 p = pos + dir * ((float(i) + 0.5) * stepLen);
		float h = max(0.0, length(p) - rEarth);
		float dR = exp(-h / 8000.0);
		float dM = exp(-h / 1200.0);
		float dO = max(0.0, 1.0 - abs(h - 25000.0) / 15000.0);
		depth += vec3(dR, dM, dO) * stepLen;
	}
	return depth;
}

vec3 evalPhysicalAtmosphere(vec3 dir, vec3 sunDir, float turbidity, float rayleighScale, float mieScale, float skyExposure, vec3 baseSkyCol, vec3 baseHorizonCol, vec3 groundCol, int drawSunDisc, int tonemapActive)
{
	vec3 d = normalize(dir);
	vec3 s = normalize(sunDir);

	float elev = d.z;
	float sunElev = s.z;
	float cosTheta = clamp(dot(d, s), -1.0, 1.0);

	// Earth atmosphere shell (meters)
	float rEarth = 6360000.0;
	float rAtmo = 6420000.0;
	vec3 camPos = vec3(0.0, 0.0, rEarth + 120.0);

	// Physical scattering & absorption coefficients (1/m)
	vec3 betaR = vec3(5.8e-6, 13.5e-6, 33.1e-6) * max(0.0, rayleighScale);
	float turb = clamp(turbidity, 0.5, 4.0);
	vec3 betaM = vec3(21.0e-6) * max(0.0, mieScale) * (0.45 + 0.55 * turb);
	vec3 betaO = vec3(0.650e-6, 1.881e-6, 0.085e-6);

	// Clamp view ray smoothly near horizon so grazing rays integrate cleanly without a harsh seam
	vec3 marchDir = normalize(vec3(d.x, d.y, max(elev, 0.008)));
	vec2 atmoHit = raySphereHit(camPos, marchDir, rAtmo);
	float tEnd = max(atmoHit.y, 1.0);
	float segLen = tEnd / 8.0;

	// Phase functions (Rayleigh + Cornette-Shanks Mie)
	float phaseR = 0.05968310 * (1.0 + cosTheta * cosTheta);
	float g = clamp(0.76 + (turb - 1.5) * 0.03, 0.66, 0.88);
	float g2 = g * g;
	float mieDen = max(0.0015, pow(max(0.001, 1.0 + g2 - 2.0 * g * cosTheta), 1.5));
	float phaseM = 0.11936621 * ((1.0 - g2) * (1.0 + cosTheta * cosTheta)) / ((2.0 + g2) * mieDen);

	vec3 viewOpt = vec3(0.0);
	vec3 sumR = vec3(0.0);
	vec3 sumM = vec3(0.0);

	// Only integrate sunlit scattering when sun isn't deeply buried beneath Earth
	float sunVis = smoothstep(-0.20, -0.02, sunElev);
	vec3 sunMarchDir = normalize(vec3(s.x, s.y, max(s.z, -0.14)));

	if (sunVis > 0.001)
	{
		for (int i = 0; i < 8; i++)
		{
			float t = (float(i) + 0.5) * segLen;
			vec3 p = camPos + marchDir * t;
			float h = max(0.0, length(p) - rEarth);
			float dR = exp(-h / 8000.0) * segLen;
			float dM = exp(-h / 1200.0) * segLen;
			float dO = max(0.0, 1.0 - abs(h - 25000.0) / 15000.0) * segLen;
			viewOpt += vec3(dR, dM, dO);

			vec3 sunOpt = atmoOpticalDepth(p, sunMarchDir, rEarth, rAtmo);
			vec3 totalExt = betaR * (viewOpt.x + sunOpt.x) + betaM * 1.11 * (viewOpt.y + sunOpt.y) + betaO * (viewOpt.z + sunOpt.z);
			vec3 trans = exp(-totalExt);

			sumR += dR * trans;
			sumM += dM * trans;
		}
	}

	float sunIntensity = 20.0 * sunVis;
	vec3 skyRadiance = (sumR * betaR * phaseR + sumM * betaM * phaseM) * sunIntensity;

	// Subtle multi-scatter ambient air fill (prevents overly dark zenith/shadows near twilight)
	float dayFill = smoothstep(-0.12, 0.25, sunElev);
	vec3 multiScatter = mix(vec3(0.09, 0.12, 0.18), vec3(0.16, 0.24, 0.38), clamp(max(elev, 0.0), 0.0, 1.0)) * dayFill * 0.28;
	skyRadiance += multiScatter;

	// Natural night sky & subtle lunar atmospheric glow when sun is below horizon
	float nightAmt = 1.0 - smoothstep(-0.16, 0.06, sunElev);
	if (nightAmt > 0.001)
	{
		vec3 nightZenith = vec3(0.006, 0.011, 0.026);
		vec3 nightHoriz = vec3(0.018, 0.028, 0.052);
		vec3 nightBase = mix(nightHoriz, nightZenith, pow(clamp(max(elev, 0.0), 0.0, 1.0), 0.55));
		float cosMoon = max(0.0, dot(d, -s));
		float moonGlow = pow(cosMoon, 48.0) * 0.14 + pow(cosMoon, 6.0) * 0.03;
		nightBase += vec3(0.18, 0.24, 0.36) * moonGlow * smoothstep(-0.05, 0.2, -sunElev);
		skyRadiance += nightBase * nightAmt;
	}

	// Crisp physical solar disc (~0.53 deg angular diameter + limb darkening + warm sunset extinction)
	if (drawSunDisc > 0 && elev > -0.01 && sunElev > -0.04)
	{
		vec3 sunGroundOpt = atmoOpticalDepth(camPos, sunMarchDir, rEarth, rAtmo);
		vec3 sunTrans = exp(-(betaR * sunGroundOpt.x + betaM * 1.11 * sunGroundOpt.y + betaO * sunGroundOpt.z));
		float disc = smoothstep(0.99972, 0.99992, cosTheta);
		float corona = pow(max(0.0, cosTheta), 640.0) * 1.2;
		float horClip = smoothstep(-0.005, 0.015, elev);
		skyRadiance += sunTrans * (disc * 32.0 + corona) * horClip;
	}

	// Smooth below-horizon ground reflection/fade (no sharp horizon line)
	if (elev < 0.0)
	{
		float gFade = smoothstep(0.0, -0.22, elev);
		vec3 gCol = max(groundCol, vec3(0.06, 0.07, 0.08)) * (0.08 + 0.65 * dayFill);
		skyRadiance = mix(skyRadiance, gCol, gFade);
	}

	skyRadiance = max(skyRadiance * max(0.05, skyExposure), vec3(0.0));

	// When Mine-imator's Tone Mapper is OFF (Classic), apply a natural filmic display curve
	// so the physical HDR sky never hard-clips into neon electric blue or blown-out cyan!
	if (tonemapActive < 1)
	{
		vec3 x = skyRadiance * 0.85;
		vec3 mapped = (x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14);
		skyRadiance = pow(clamp(mapped, 0.0, 1.0), vec3(1.0 / 2.2));
	}

	return skyRadiance;
}
