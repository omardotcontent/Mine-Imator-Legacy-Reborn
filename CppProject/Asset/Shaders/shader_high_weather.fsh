varying vec2 vTexCoord;

uniform vec2 uScreenSize;
uniform float uTime;
uniform float uRain;
uniform float uSnow;
uniform float uWind;
uniform float uLensDrops;

float hash21(vec2 p)
{
	p = fract(p * vec2(123.34, 456.21));
	p += dot(p, p + 45.32);
	return fract(p.x * p.y);
}

// Multi-layer falling rain streaks
float rainLayer(vec2 uv, float scale, float speed, float t)
{
	vec2 p = uv;
	p.x += p.y * uWind * 0.45;
	p *= vec2(scale * 2.6, scale * 0.22);
	p.y -= t * speed;
	
	vec2 id = floor(p);
	vec2 f = fract(p) - 0.5;
	float rnd = hash21(id);
	if (rnd < 0.72)
		return 0.0;
	
	float xOff = (fract(rnd * 17.3) - 0.5) * 0.55;
	float dx = abs(f.x - xOff);
	float streak = smoothstep(0.09, 0.01, dx) * smoothstep(0.48, 0.0, abs(f.y));
	return streak * (0.4 + 0.6 * fract(rnd * 31.7));
}

// Multi-layer drifting snowflakes
float snowLayer(vec2 uv, float scale, float speed, float t)
{
	vec2 p = uv * scale;
	p.y -= t * speed;
	p.x -= t * uWind * speed * 0.55;
	
	vec2 id = floor(p);
	vec2 f = fract(p) - 0.5;
	float rnd = hash21(id);
	if (rnd < 0.65)
		return 0.0;
	
	vec2 wobble = vec2(sin(t * 2.2 + rnd * 6.28) * 0.22, cos(t * 1.7 + rnd * 6.28) * 0.15);
	float d = length(f - wobble);
	float size = 0.06 + 0.08 * fract(rnd * 13.7);
	return smoothstep(size, size * 0.15, d);
}

// Soft out-of-focus foreground bokeh snowflakes
float snowBokehLayer(vec2 uv, float scale, float speed, float t)
{
	vec2 p = uv * scale;
	p.y -= t * speed;
	p.x -= t * uWind * speed * 0.65;
	
	vec2 id = floor(p);
	vec2 f = fract(p) - 0.5;
	float rnd = hash21(id + vec2(17.3, 41.9));
	if (rnd < 0.84)
		return 0.0;
	
	vec2 wobble = vec2(sin(t * 1.6 + rnd * 6.28) * 0.24, cos(t * 1.2 + rnd * 6.28) * 0.16);
	float d = length(f - wobble);
	float rad = 0.14 + 0.12 * fract(rnd * 23.1);
	float disc = smoothstep(rad, rad * 0.35, d) * 0.42;
	float rim = smoothstep(rad, rad * 0.72, d) * smoothstep(rad * 0.45, rad * 0.75, d) * 0.18;
	return disc + rim;
}

// Spherical dome refractive camera lens droplets + trailing micro-beads + optical rim/caustic
vec4 lensDropLayer(vec2 uv, float scale, float speed, float t, float aspect)
{
	vec2 p = vec2(uv.x * aspect, uv.y) * scale;
	p.y -= t * speed;
	
	vec2 id = floor(p);
	vec2 f = fract(p) - 0.5;
	float rnd = hash21(id);
	if (rnd > clamp(uLensDrops * 0.85, 0.0, 0.92))
		return vec4(0.0);
	
	float wiggle = sin(t * 1.5 + rnd * 6.2831) * 0.09 + sin(t * 3.1 + rnd * 12.56) * 0.03;
	float slide = sin(t * 1.1 + rnd * 6.2831) * 0.14;
	vec2 dropPos = vec2((fract(rnd * 19.1) - 0.5) * 0.42 + wiggle, slide);
	vec2 delta = f - dropPos;
	// Subtle teardrop gravity squash
	vec2 domeD = vec2(delta.x, delta.y * 0.78);
	float rad = 0.13 + 0.075 * fract(rnd * 7.3);
	float r = length(domeD) / max(rad, 0.001);
	
	vec2 refr = vec2(0.0);
	float hi = 0.0;
	float mask = 0.0;
	
	if (r < 1.0)
	{
		float edgeSoft = smoothstep(1.0, 0.72, r);
		vec2 nxy = domeD / max(rad, 0.001);
		float nz = sqrt(max(0.0, 1.0 - min(0.99, dot(nxy, nxy))));
		// Convex water-lens refraction bends rays inward
		refr = -nxy * (0.45 + 0.55 * nz) * edgeSoft * 0.048;
		// Top specular sky rim + bright internal bottom caustic crescent
		float topRim = smoothstep(0.42, 0.92, r) * smoothstep(-0.15, -0.78, nxy.y) * 0.42;
		float botCaustic = smoothstep(0.28, 0.86, r) * smoothstep(0.18, 0.78, nxy.y) * 0.34;
		hi = (topRim + botCaustic) * edgeSoft;
		mask = edgeSoft;
	}
	
	// Trailing wet micro-droplets along the upper slide trail
	for (int m = 0; m < 2; m++)
	{
		float mf = float(m + 1);
		vec2 trailPos = vec2(dropPos.x - wiggle * (0.28 * mf), dropPos.y - (0.14 * mf + 0.05 * fract(rnd * (11.0 + mf * 5.0))));
		vec2 td = f - trailPos;
		float tRad = rad * (0.34 - 0.07 * mf);
		float tr = length(td) / max(tRad, 0.001);
		if (tr < 1.0)
		{
			float tMask = smoothstep(1.0, 0.45, tr) * (0.65 - 0.20 * mf);
			refr += -(td / max(tRad, 0.001)) * tMask * 0.018;
			hi += smoothstep(0.25, 0.85, tr) * tMask * 0.18;
			mask = max(mask, tMask * 0.6);
		}
	}
	
	return vec4(refr, hi, mask);
}

void main()
{
	vec2 uv = vTexCoord;
	float aspect = uScreenSize.x / max(1.0, uScreenSize.y);
	float dropHighlight = 0.0;
	
	if (uLensDrops > 0.001)
	{
		vec4 d1 = lensDropLayer(uv, 7.5, 0.22, uTime, aspect);
		vec4 d2 = lensDropLayer(uv + vec2(0.37, 0.19), 13.0, 0.32, uTime, aspect);
		vec2 totOff = (d1.xy + d2.xy * 0.65) * clamp(uLensDrops, 0.0, 1.5);
		uv = clamp(uv + totOff, vec2(0.001), vec2(0.999));
		dropHighlight = clamp((d1.z + d2.z * 0.65) * clamp(uLensDrops, 0.0, 1.5), 0.0, 0.48);
	}
	
	vec4 base = texture2D(gm_BaseTexture, uv);
	vec3 col = base.rgb;
	float sceneLum = dot(col, vec3(0.2126, 0.7152, 0.0722));
	// Adapt droplet glint to ambient scene luminance so droplets don't glow neon in darkness
	col += vec3(0.86, 0.93, 1.0) * dropHighlight * clamp(0.22 + sceneLum * 1.25, 0.22, 1.15);
	
	vec2 wuv = vec2(vTexCoord.x * aspect, vTexCoord.y);
	
	if (uRain > 0.001)
	{
		float r = 0.0;
		r += rainLayer(wuv, 24.0, 3.8, uTime) * 0.55;
		r += rainLayer(wuv + vec2(1.7, 0.4), 42.0, 3.1, uTime) * 0.35;
		r += rainLayer(wuv + vec2(4.3, 2.1), 68.0, 2.4, uTime) * 0.22;
		float rainAmt = clamp(r * uRain, 0.0, 0.75);
		if (rainAmt > 0.005)
		{
			vec2 rainRefrUV = clamp(uv + vec2(0.0045, -0.0025) * rainAmt, vec2(0.001), vec2(0.999));
			vec3 refrCol = texture2D(/* lod0 */gm_BaseTexture, rainRefrUV).rgb;
			vec3 rainTint = mix(vec3(0.20, 0.25, 0.34), vec3(0.88, 0.93, 1.0), clamp(sceneLum * 1.35 + 0.16, 0.0, 1.0));
			col = mix(col, mix(refrCol, rainTint, 0.58), rainAmt);
		}
	}
	
	if (uSnow > 0.001)
	{
		float s = 0.0;
		s += snowBokehLayer(wuv + vec2(0.9, 2.7), 6.5, 0.72, uTime) * 0.55;
		s += snowLayer(wuv, 14.0, 0.55, uTime) * 0.65;
		s += snowLayer(wuv + vec2(2.3, 1.1), 26.0, 0.40, uTime) * 0.45;
		s += snowLayer(wuv + vec2(5.7, 3.4), 44.0, 0.28, uTime) * 0.30;
		vec3 snowTint = mix(vec3(0.58, 0.64, 0.74), vec3(0.97, 0.99, 1.0), clamp(sceneLum * 1.2 + 0.25, 0.0, 1.0));
		col = mix(col, snowTint, clamp(s * uSnow, 0.0, 0.88));
	}
	
	gl_FragColor = vec4(col, base.a);
}
