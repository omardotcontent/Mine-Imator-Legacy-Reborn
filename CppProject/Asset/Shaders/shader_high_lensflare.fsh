varying vec2 vTexCoord;

uniform sampler2D uOcclusionMask;
uniform vec2 uSunScreenPos;
uniform vec2 uScreenSize;
uniform vec4 uColor;
uniform float uIntensity;
uniform float uGhosts;
uniform float uHalo;
uniform float uStarburst;
uniform float uVisibility;

float hexDist(vec2 p)
{
	p = abs(p);
	return max(dot(p, normalize(vec2(1.0, 1.73205))), p.x);
}

float ghostHex(vec2 uv, vec2 pos, float radius, float aspect)
{
	vec2 d = uv - pos;
	d.x *= aspect;
	float h = hexDist(d);
	float fill = smoothstep(radius, radius * 0.42, h) * 0.72;
	float ring = smoothstep(radius, radius * 0.78, h) * smoothstep(radius * 0.48, radius * 0.80, h) * 0.45;
	return fill + ring;
}

vec3 ghostHexChroma(vec2 uv, vec2 pos, vec2 axisDir, float radius, float aspect)
{
	vec2 disp = axisDir * (radius * 0.14);
	float r = ghostHex(uv, pos + disp, radius * 1.02, aspect);
	float g = ghostHex(uv, pos, radius, aspect);
	float b = ghostHex(uv, pos - disp, radius * 0.98, aspect);
	return vec3(r, g, b);
}

float sampleSunOpen(vec2 sunPos, float aspect)
{
	float rad = 0.012;
	float occ = 1.0 - texture2D(/* lod0 */uOcclusionMask, clamp(sunPos, vec2(0.0), vec2(1.0))).r;
	for (int k = 0; k < 8; k++)
	{
		float ang = float(k) * 0.78539816;
		vec2 off = vec2(cos(ang) / max(aspect, 0.1), sin(ang)) * rad;
		occ += 1.0 - texture2D(/* lod0 */uOcclusionMask, clamp(sunPos + off, vec2(0.0), vec2(1.0))).r;
	}
	return occ / 9.0;
}

void main()
{
	vec4 base = texture2D(gm_BaseTexture, vTexCoord);
	if (uVisibility <= 0.001 || uIntensity <= 0.001)
	{
		gl_FragColor = base;
		return;
	}
	
	float aspect = uScreenSize.x / max(1.0, uScreenSize.y);
	
	// Aspect-correct 9-tap soft ring occlusion check so flare fades smoothly behind thin objects
	float sunOpen = sampleSunOpen(uSunScreenPos, aspect) * uVisibility;
	
	if (sunOpen <= 0.001)
	{
		gl_FragColor = base;
		return;
	}
	
	vec2 toSun = vTexCoord - uSunScreenPos;
	vec2 toSunAsp = vec2(toSun.x * aspect, toSun.y);
	float dSun = length(toSunAsp);
	
	vec3 flare = vec3(0.0);
	
	// 1. Multi-frequency 12-point diffraction starburst with spectral fringe + anamorphic streak
	if (uStarburst > 0.001)
	{
		float angle = atan(toSunAsp.y, toSunAsp.x);
		float rays = pow(abs(cos(angle * 3.0)), 16.0) * 0.62 + pow(abs(cos(angle * 6.0 + 0.2618)), 28.0) * 0.38;
		float starburst = rays * exp(-dSun * 4.2);
		float specPhase = dSun * 18.0 + angle * 2.0;
		vec3 prismTint = vec3(0.92 + 0.14 * sin(specPhase), 0.94 + 0.12 * sin(specPhase + 2.094), 0.96 + 0.14 * sin(specPhase + 4.189));
		float streak = exp(-abs(toSunAsp.y) * 44.0) * exp(-abs(toSunAsp.x) * 2.0) * 0.56;
		float core = exp(-dSun * 10.5) * 0.45;
		flare += uColor.rgb * (starburst * prismTint + streak * vec3(0.88, 0.94, 1.05) + core) * uStarburst;
	}
	
	// 2. Chromatic halo ring centered opposite/around optical axis
	if (uHalo > 0.001)
	{
		vec2 axis = vec2(0.5, 0.5) - uSunScreenPos;
		vec2 haloCenter = vec2(0.5, 0.5) + axis * 0.35;
		vec2 hd = vTexCoord - haloCenter;
		hd.x *= aspect;
		float hr = length(hd);
		float ringR = smoothstep(0.07, 0.0, abs(hr - 0.36));
		float ringG = smoothstep(0.07, 0.0, abs(hr - 0.38));
		float ringB = smoothstep(0.07, 0.0, abs(hr - 0.40));
		flare += vec3(ringR, ringG, ringB) * uColor.rgb * 0.22 * uHalo;
	}
	
	// 3. Chromatically-dispersed hexagonal cinema ghosts along sun-to-center optical axis
	if (uGhosts > 0.001)
	{
		vec2 axis = vec2(0.5, 0.5) - uSunScreenPos;
		vec2 axisDir = axis / max(length(axis), 0.001);
		vec3 g = vec3(0.0);
		g += vec3(1.0, 0.65, 0.35) * ghostHexChroma(vTexCoord, uSunScreenPos + axis * 0.55, axisDir, 0.055, aspect) * 0.25;
		g += vec3(0.55, 0.85, 1.0) * ghostHexChroma(vTexCoord, uSunScreenPos + axis * 0.90, axisDir, 0.032, aspect) * 0.30;
		g += vec3(0.95, 0.55, 0.85) * ghostHexChroma(vTexCoord, uSunScreenPos + axis * 1.35, axisDir, 0.075, aspect) * 0.22;
		g += vec3(0.65, 1.0, 0.70) * ghostHexChroma(vTexCoord, uSunScreenPos + axis * 1.75, axisDir, 0.042, aspect) * 0.28;
		g += vec3(1.0, 0.80, 0.45) * ghostHexChroma(vTexCoord, uSunScreenPos + axis * 2.15, axisDir, 0.110, aspect) * 0.18;
		flare += g * uColor.rgb * uGhosts;
	}
	
	gl_FragColor = vec4(base.rgb + flare * uIntensity * sunOpen, base.a);
}
