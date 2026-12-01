uniform sampler2D uTexture; // static

uniform float uSampleIndex;
uniform int uAlphaHash;

uniform int uFogShow;
uniform vec4 uFogColor; // static
uniform float uFogDistance; // static
uniform float uFogSize; // static
uniform float uFogHeight; // static

// Atmospheric Mie scatter & Analytical Exponential Height Mist
uniform vec3 uSunDir; // static
uniform int uHeightFogEnable; // static
uniform float uHeightFogHeight; // static
uniform float uHeightFogDensity; // static

uniform vec3 uCameraPosition; // static

varying vec3 vPosition;
uniform vec4 uMirrorClipPlane; // static
varying vec4 vColor;
varying vec2 vTexCoord;
varying float vDepth;

float getFog()
{
	float fog;
	if (uFogShow > 0)
	{
		float fogDepth = distance(vPosition, uCameraPosition);
		float dLin = clamp(1.0 - (uFogDistance - fogDepth) / max(1.0, uFogSize), 0.0, 1.0);
		// Smooth physical S-curve aerial perspective falloff
		fog = dLin * dLin * (3.0 - 2.0 * dLin);
		fog *= clamp(1.0 - (vPosition.z - uFogHeight) / max(1.0, uFogSize), 0.0, 1.0);
	}
	else
		fog = 0.0;
	
	return fog;
}

float getHeightMist()
{
	if (uHeightFogEnable < 1 || uHeightFogDensity <= 0.0001)
		return 0.0;
	// Exact analytical 3D ray integral through exponential height mist layer
	float dist = distance(vPosition, uCameraPosition);
	if (dist <= 0.01)
		return 0.0;
	float b = 1.0 / 120.0;
	float h0 = uCameraPosition.z - uHeightFogHeight;
	float h1 = vPosition.z - uHeightFogHeight;
	float dh = h1 - h0;
	float avgDens = 0.0;
	if (h0 <= 0.0 && h1 <= 0.0)
	{
		avgDens = 1.0;
	}
	else if (h0 >= 0.0 && h1 >= 0.0)
	{
		float bdh = b * dh;
		if (abs(bdh) > 0.001)
			avgDens = (exp(-b * h0) - exp(-b * h1)) / bdh;
		else
			avgDens = exp(-b * 0.5 * (h0 + h1));
	}
	else
	{
		float tCross = clamp(-h0 / dh, 0.0, 1.0);
		float belowFrac = (h0 < 0.0) ? tCross : (1.0 - tCross);
		float aboveFrac = 1.0 - belowFrac;
		float hTop = max(h0, h1);
		float bhTop = max(b * hTop, 0.0001);
		float aboveAvg = (1.0 - exp(-bhTop)) / bhTop;
		avgDens = belowFrac + aboveFrac * aboveAvg;
	}
	float opticalDepth = dist * clamp(avgDens, 0.0, 1.0) * (uHeightFogDensity * 0.0022);
	return clamp(1.0 - exp(-opticalDepth), 0.0, 1.0);
}

float evalMiePhase(float cosTheta, float g)
{
	float g2 = g * g;
	float den = max(0.004, 1.0 + g2 - 2.0 * g * cosTheta);
	return (1.0 - g2) / (4.0 * 3.14159265 * pow(den, 1.5));
}

float hash(vec2 c)
{
	return fract(10000.0 * sin(17.0 * c.x + 0.1 * c.y) *
	(0.1 + abs(sin(13.0 * c.y + c.x))));
}

void main()
{
	if (dot(uMirrorClipPlane.xyz, uMirrorClipPlane.xyz) > 0.25 && dot(vPosition, uMirrorClipPlane.xyz) + uMirrorClipPlane.w < -0.25)
		discard;
	vec2 tex = vTexCoord;
	vec4 baseColor = vColor * texture2D(uTexture, tex);
	
	if (baseColor.a > 0.0)
	{
		float distFog = getFog();
		float heightMist = getHeightMist();
		vec3 viewDir = normalize(vPosition - uCameraPosition);
		vec3 sDir = normalize(uSunDir);
		// Dual-lobe Henyey-Greenstein Mie forward scatter (suppressed when sun is below horizon)
		float sunVis = smoothstep(-0.14, 0.14, sDir.z);
		float cosT = clamp(dot(viewDir, sDir), -1.0, 1.0);
		float mieTight = clamp(evalMiePhase(cosT, 0.72) * 0.45, 0.0, 1.0);
		float mieBroad = clamp(evalMiePhase(cosT, 0.32) * 1.15, 0.0, 1.0);
		float sunScatter = clamp((mieTight * 0.70 + mieBroad * 0.45) * sunVis, 0.0, 1.0);
		gl_FragColor = vec4(distFog, heightMist, sunScatter, 1.0);
	}
	else
		discard;
	
	if (uAlphaHash > 0 && (baseColor.a < hash(vec2(hash(vPosition.xy + (uSampleIndex / 255.0)), vPosition.z + (uSampleIndex / 255.0)))))
		discard;
}
