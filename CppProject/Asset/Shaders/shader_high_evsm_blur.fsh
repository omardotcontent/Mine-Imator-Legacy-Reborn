/// shader_high_evsm_blur
/// @desc Depth-Slab-Centered EVSM-4 Moment Conversion (Pass 0) & Separable Gaussian Blur (Pass 1)
/// Zooms around scene depth center dCenter so FP16 (RGBA16F) achieves high effective exponent (c_eff = 15..22.5) without overflow!

#define EVSM_C 5.0

varying vec2 vTexCoord;

uniform vec2 uTexelStep;
uniform vec2 uEvsmSlab;
uniform int uConvertDepth;

float unpackShadowDepthEvsm(vec4 c)
{
	return clamp(c.r + c.g / 255.0 + c.b / (255.0 * 255.0), 0.0, 1.0);
}

vec4 fetchMoments(vec2 uv)
{
	vec2 cuv = clamp(uv, vec2(0.0005), vec2(0.9995));
	vec4 tex = texture2D(/* lod0 */gm_BaseTexture, cuv);
	if (uConvertDepth > 0)
	{
		float d = unpackShadowDepthEvsm(tex);
		float w = clamp((d - uEvsmSlab.x) * uEvsmSlab.y, -1.0, 1.0);
		float pos = exp(EVSM_C * w);
		float neg = -exp(-EVSM_C * w);
		return vec4(pos, pos * pos, neg, neg * neg);
	}
	return tex;
}

void main()
{
	// 9-tap Gaussian kernel (sigma ~ 2.0)
	vec4 acc = fetchMoments(vTexCoord) * 0.22702703;
	acc += (fetchMoments(vTexCoord + uTexelStep * 1.0) + fetchMoments(vTexCoord - uTexelStep * 1.0)) * 0.19459459;
	acc += (fetchMoments(vTexCoord + uTexelStep * 2.0) + fetchMoments(vTexCoord - uTexelStep * 2.0)) * 0.12162162;
	acc += (fetchMoments(vTexCoord + uTexelStep * 3.0) + fetchMoments(vTexCoord - uTexelStep * 3.0)) * 0.05405405;
	acc += (fetchMoments(vTexCoord + uTexelStep * 4.0) + fetchMoments(vTexCoord - uTexelStep * 4.0)) * 0.01621622;
	gl_FragColor = acc;
}
