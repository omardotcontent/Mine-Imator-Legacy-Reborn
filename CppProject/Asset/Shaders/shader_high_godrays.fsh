#define MAXSAMPLES 96

varying vec2 vTexCoord;

uniform sampler2D uOcclusionMask;
uniform vec2 uScreenSize;
uniform vec2 uSunScreenPos;
uniform vec4 uSunColor;
uniform int uSamples;
uniform float uDensity;
uniform float uDecay;
uniform float uWeight;
uniform float uExposure;
uniform float uSunVisibility;

float screenNoise(vec2 px)
{
	return fract(52.9829189 * fract(dot(px, vec2(0.06711056, 0.00583715))));
}

void main()
{
	vec4 baseColor = texture2D(gm_BaseTexture, vTexCoord);
	
	if (uSunVisibility <= 0.001 || uExposure <= 0.001)
	{
		gl_FragColor = baseColor;
		return;
	}
	
	int sampleCount = clamp(uSamples, 8, MAXSAMPLES);
	vec2 deltaTexCoord = (vTexCoord - uSunScreenPos);
	deltaTexCoord *= (1.0 / float(sampleCount)) * uDensity;
	
	vec2 screenSz = max(uScreenSize, vec2(1.0, 1.0));
	float aspect = screenSz.x / screenSz.y;
	
	// True pixel-space IGN dither eliminates radial banding at any resolution (1080p/4K)
	float jitter = screenNoise(vTexCoord * screenSz);
	vec2 texCoord = vTexCoord - deltaTexCoord * jitter;
	
	float illuminationDecay = 1.0;
	float shafts = 0.0;
	
	for (int i = 0; i < MAXSAMPLES; i++)
	{
		if (i >= sampleCount)
			break;
		
		texCoord -= deltaTexCoord;
		
		// Smooth viewport-edge fade prevents harsh ray clipping at screen borders
		if (texCoord.x >= 0.0 && texCoord.x <= 1.0 && texCoord.y >= 0.0 && texCoord.y <= 1.0)
		{
			vec2 border = smoothstep(vec2(0.0), vec2(0.05), texCoord) * (vec2(1.0) - smoothstep(vec2(0.95), vec2(1.0), texCoord));
			float borderFade = border.x * border.y;
			
			// Occlusion mask: 0 = sky (unoccluded), 1 = geometry (occluded)
			float occ = texture2D(/* lod0 */uOcclusionMask, texCoord).r;
			float skyOpen = 1.0 - occ;
			
			// Aspect-correct Mie-like radial falloff around the sun disc
			vec2 dSun = texCoord - uSunScreenPos;
			dSun.x *= aspect;
			float distToSun = length(dSun);
			float radialFalloff = exp(-distToSun * 1.45) * (0.35 + 0.65 / (1.0 + distToSun * distToSun * 3.5));
			
			shafts += skyOpen * radialFalloff * borderFade * illuminationDecay * uWeight;
		}
		
		illuminationDecay *= uDecay;
	}
	
	// Soft HDR highlight shoulder prevents overlapping shafts from clipping to flat white
	float rawShaft = max(shafts * uExposure * uSunVisibility, 0.0);
	float softShaft = rawShaft / (1.0 + rawShaft * 0.22);
	vec3 rayColor = uSunColor.rgb * softShaft;
	gl_FragColor = vec4(baseColor.rgb + rayColor, baseColor.a);
}
