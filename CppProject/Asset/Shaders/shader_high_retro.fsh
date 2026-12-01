varying vec2 vTexCoord;

uniform vec2 uScreenSize;
uniform float uTime;
uniform float uPixelate;
uniform int uDither;
uniform float uColors;
uniform float uScanlines;
uniform float uCurvature;
uniform float uVHS;

float bayer4x4(vec2 pos)
{
	int x = int(mod(pos.x, 4.0));
	int y = int(mod(pos.y, 4.0));
	int idx = y * 4 + x;
	if (idx == 0)  return  0.0 / 16.0;
	if (idx == 1)  return  8.0 / 16.0;
	if (idx == 2)  return  2.0 / 16.0;
	if (idx == 3)  return 10.0 / 16.0;
	if (idx == 4)  return 12.0 / 16.0;
	if (idx == 5)  return  4.0 / 16.0;
	if (idx == 6)  return 14.0 / 16.0;
	if (idx == 7)  return  6.0 / 16.0;
	if (idx == 8)  return  3.0 / 16.0;
	if (idx == 9)  return 11.0 / 16.0;
	if (idx == 10) return  1.0 / 16.0;
	if (idx == 11) return  9.0 / 16.0;
	if (idx == 12) return 15.0 / 16.0;
	if (idx == 13) return  7.0 / 16.0;
	if (idx == 14) return 13.0 / 16.0;
	return 5.0 / 16.0;
}

float hash11(float p)
{
	return fract(sin(p * 127.1) * 43758.5453);
}

vec3 rgbToYiq(vec3 c)
{
	return vec3(
		0.299 * c.r + 0.587 * c.g + 0.114 * c.b,
		0.5957 * c.r - 0.2745 * c.g - 0.3213 * c.b,
		0.2115 * c.r - 0.5226 * c.g + 0.3111 * c.b
	);
}

vec3 yiqToRgb(vec3 y)
{
	return vec3(
		y.x + 0.9563 * y.y + 0.6210 * y.z,
		y.x - 0.2721 * y.y - 0.6474 * y.z,
		y.x - 1.1070 * y.y + 1.7046 * y.z
	);
}

void main()
{
	vec2 uv = vTexCoord;
	float bezelMask = 1.0;
	
	// CRT Barrel Curvature + smooth rounded glass bezel edge
	if (uCurvature > 0.001)
	{
		vec2 cc = uv * 2.0 - 1.0;
		vec2 offset = abs(cc.yx) / max(1.2, 6.0 - uCurvature * 4.2);
		cc = cc + cc * offset * offset;
		uv = cc * 0.5 + 0.5;
		if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0)
		{
			gl_FragColor = vec4(0.0, 0.0, 0.0, 1.0);
			return;
		}
		float cornerRad = 0.06 * clamp(uCurvature, 0.0, 1.5);
		vec2 q = abs(cc) - (vec2(1.0) - vec2(cornerRad));
		float boxDist = length(max(q, vec2(0.0))) + min(max(q.x, q.y), 0.0) - cornerRad;
		bezelMask = 1.0 - smoothstep(-0.045, 0.002, boxDist);
		if (bezelMask <= 0.001)
		{
			gl_FragColor = vec4(0.0, 0.0, 0.0, 1.0);
			return;
		}
	}
	
	// VHS horizontal sync jitter & tracking head-switch band
	float vhsSnow = 0.0;
	if (uVHS > 0.001)
	{
		float scanRow = floor(uv.y * uScreenSize.y * 0.5);
		float frameTick = floor(uTime * 12.0);
		float lineNoise = (hash11(scanRow + frameTick * 17.3) - 0.5);
		float glitchBand = smoothstep(0.94, 1.0, sin(uv.y * 14.0 + uTime * 0.35));
		uv.x += (lineNoise * 0.0015 + glitchBand * 0.008 * lineNoise) * uVHS;
		uv.x = clamp(uv.x, 0.0, 1.0);
		float snowHash = hash11(floor(uv.x * uScreenSize.x * 0.35) * 1.37 + scanRow * 53.1 + frameTick * 9.7);
		vhsSnow = smoothstep(0.965, 1.0, snowHash) * glitchBand * clamp(uVHS, 0.0, 1.5) * 0.45;
	}
	
	// Pixelation
	vec2 sampleUV = uv;
	if (uPixelate > 1.01)
	{
		vec2 grid = max(vec2(1.0), floor(uScreenSize / uPixelate));
		sampleUV = (floor(uv * grid) + 0.5) / grid;
	}
	
	vec4 base = texture2D(gm_BaseTexture, sampleUV);
	vec3 col = base.rgb;
	
	// Authentic VHS YIQ horizontal chroma smear (crisp Y luma, bandwidth-limited lagging I/Q)
	if (uVHS > 0.001)
	{
		vec3 yiqCenter = rgbToYiq(col);
		float bleedStep = 0.0024 * clamp(uVHS, 0.0, 2.0);
		vec2 iqAccum = vec2(0.0);
		float wSum = 0.0;
		for (int t = 0; t < 5; t++)
		{
			float offX = (float(t) - 1.5) * bleedStep;
			vec2 cUV = clamp(sampleUV + vec2(offX, 0.0), vec2(0.0), vec2(1.0));
			vec3 cYiq = rgbToYiq(texture2D(/* lod0 */gm_BaseTexture, cUV).rgb);
			float w = 1.0 - abs(float(t) - 2.0) * 0.25;
			iqAccum += cYiq.yz * w;
			wSum += w;
		}
		vec2 iqBlur = iqAccum / max(wSum, 0.001);
		vec3 vhsCol = clamp(yiqToRgb(vec3(yiqCenter.x, mix(yiqCenter.yz, iqBlur, clamp(uVHS * 0.85, 0.0, 1.0)))), 0.0, 1.0);
		col = clamp(vhsCol + vec3(vhsSnow), 0.0, 1.0);
	}
	
	// PS1 Ordered Bayer Dithering & Color Quantization
	if (uDither > 0)
	{
		float levels = max(2.0, uColors);
		vec2 ditherCoord = (uPixelate > 1.01) ? floor((uv * uScreenSize) / uPixelate) : floor(uv * uScreenSize);
		float b = bayer4x4(ditherCoord) - 0.5;
		col = clamp(floor((col + b / levels) * levels + 0.5) / levels, 0.0, 1.0);
	}
	
	// CRT Scanlines + subtle RGB aperture-grille phosphor triad mask
	if (uScanlines > 0.001)
	{
		float scanStr = clamp(uScanlines, 0.0, 1.0);
		float scan = 0.5 + 0.5 * sin(uv.y * uScreenSize.y * 3.14159265);
		col *= mix(1.0, 0.55 + 0.45 * scan, scanStr);
		float subPx = mod(floor(uv.x * uScreenSize.x), 3.0);
		vec3 phosphor = (subPx < 0.5) ? vec3(1.12, 0.94, 0.94) : ((subPx < 1.5) ? vec3(0.94, 1.12, 0.94) : vec3(0.94, 0.94, 1.12));
		col *= mix(vec3(1.0), phosphor, scanStr * 0.35);
	}
	
	col *= bezelMask;
	gl_FragColor = vec4(clamp(col, 0.0, 1.0), base.a);
}
