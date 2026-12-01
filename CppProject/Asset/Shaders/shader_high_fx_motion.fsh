varying vec2 vTexCoord;

uniform sampler2D uDepthBuffer;

uniform vec2 uScreenSize;
uniform float uNear;
uniform float uFar;
uniform mat4 uProjMatrixInv;
uniform mat4 uViewInvMatrix;
uniform mat4 uPrevViewProjMatrix;

uniform float uTime;
uniform float uMotionBlur;
uniform float uRadialBlur;
uniform float uSpeedLines;
uniform float uSpeedLinesRadius;
uniform vec4 uSpeedLinesColor;

float unpackDepth(vec4 c)
{
	if (c.a < 0.99)
		return 1.0;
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

float hash11(float p)
{
	p = fract(p * 0.1031);
	p *= p + 33.33;
	p *= p + p;
	return fract(p);
}

float ignMotion(vec2 px)
{
	return fract(52.9829189 * fract(dot(px, vec2(0.06711056, 0.00583715))));
}

void main()
{
	vec4 base = texture2D(gm_BaseTexture, vTexCoord);
	vec3 col = base.rgb;
	vec2 screenSz = max(uScreenSize, vec2(1.0, 1.0));
	float aspect = screenSz.x / screenSz.y;
	
	vec2 velocity = vec2(0.0);
	float centerDepth = 1.0;
	bool useDepthGate = (uMotionBlur > 0.001);
	
	// 1. Velocity Camera / Scene Motion Blur
	if (useDepthGate)
	{
		centerDepth = unpackDepth(texture2D(/* lod0 */uDepthBuffer, vTexCoord));
		vec3 viewPos = posFromBuffer(vTexCoord, centerDepth);
		vec4 worldPos = uViewInvMatrix * vec4(viewPos, 1.0);
		vec4 prevClip = uPrevViewProjMatrix * worldPos;
		if (prevClip.w > 0.0001)
		{
			vec2 prevUV = (prevClip.xy / prevClip.w) * 0.5 + 0.5;
			prevUV.y = 1.0 - prevUV.y;
			vec2 v = (vTexCoord - prevUV) * uMotionBlur * 0.5;
			float vLen = length(v);
			if (vLen > 0.04)
				v = (v / vLen) * 0.04;
			velocity += v;
		}
	}
	
	// 2. Radial Action Zoom Blur
	if (uRadialBlur > 0.001)
	{
		vec2 toCenter = vec2(0.5, 0.5) - vTexCoord;
		velocity += toCenter * (uRadialBlur * 0.08);
	}
	
	// IGN-jittered 13-tap depth-weighted motion blur (eliminates stepping & background bleed over foreground)
	if (length(velocity) > 0.0002)
	{
		float jit = ignMotion(vTexCoord * screenSz) - 0.5;
		vec3 acc = base.rgb;
		float wSum = 1.0;
		for (int i = 0; i < 12; i++)
		{
			float fracT = ((float(i) + 0.5 + jit) / 12.0) * 2.0 - 1.0;
			vec2 suv = clamp(vTexCoord + velocity * fracT, vec2(0.001), vec2(0.999));
			float w = 1.0 - abs(fracT) * 0.35;
			if (useDepthGate)
			{
				float sDepth = unpackDepth(texture2D(/* lod0 */uDepthBuffer, suv));
				float depthDiff = sDepth - centerDepth;
				float fgReject = (depthDiff > 0.0) ? exp(-depthDiff * 38.0) : 1.0;
				w *= mix(0.25, 1.0, fgReject);
			}
			acc += texture2D(/* lod0 */gm_BaseTexture, suv).rgb * w;
			wSum += w;
		}
		col = acc / max(wSum, 0.001);
	}
	
	// 3. Aspect-Correct Tapered Anime / Manga Action Speed Lines
	if (uSpeedLines > 0.001)
	{
		vec2 p = vTexCoord - vec2(0.5);
		p.x *= aspect;
		float r = length(p);
		float ang = atan(p.y, p.x);
		float angNorm = (ang + 3.14159265) / 6.28318530;
		
		float tick = floor(uTime * 14.0);
		float s1Pos = angNorm * 92.0;
		float s2Pos = angNorm * 184.0;
		float sector1 = floor(s1Pos);
		float sector2 = floor(s2Pos);
		float frac1 = abs(fract(s1Pos) - 0.5) * 2.0;
		float frac2 = abs(fract(s2Pos) - 0.5) * 2.0;
		float rnd1 = hash11(sector1 + tick * 19.7);
		float rnd2 = hash11(sector2 + tick * 37.3);
		
		float innerR = mix(0.16, 0.74, uSpeedLinesRadius) + rnd1 * 0.14;
		float taper1 = smoothstep(innerR, innerR + 0.22, r);
		float taper2 = smoothstep(innerR * 0.90, innerR + 0.14, r);
		float spike1 = smoothstep(0.78, 0.95, rnd1) * taper1 * (1.0 - smoothstep(0.0, max(0.02, taper1 * 0.90), frac1));
		float spike2 = smoothstep(0.84, 0.97, rnd2) * taper2 * (1.0 - smoothstep(0.0, max(0.02, taper2 * 0.85), frac2));
		float lineMask = clamp((spike1 + spike2) * uSpeedLines, 0.0, 1.0);
		
		col = mix(col, uSpeedLinesColor.rgb, lineMask);
	}
	
	gl_FragColor = vec4(col, base.a);
}
