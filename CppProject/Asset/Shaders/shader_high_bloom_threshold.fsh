uniform float uThreshold;
uniform vec2 uScreenSize;

varying vec2 vTexCoord;

vec3 bloomPrefilter(vec3 c)
{
	vec3 col = clamp(c, vec3(0.0), vec3(64.0));
	float maxC = max(col.r, max(col.g, col.b));
	float luma = dot(col, vec3(0.2126, 0.7152, 0.0722));
	// Blend max-channel & perceptual luma so saturated emissive lights bloom richly without whiteout
	float br = mix(luma, maxC, 0.72);
	float knee = max(uThreshold * 0.55, 0.08);
	float soft = clamp(br - uThreshold + knee, 0.0, 2.0 * knee);
	soft = (soft * soft) / max(4.0 * knee, 0.0001);
	float contrib = max(soft, br - uThreshold) / max(br, 0.0001);
	return col * max(contrib, 0.0);
}

float bloomKaris(vec3 c)
{
	float l = dot(c, vec3(0.2126, 0.7152, 0.0722));
	return 1.0 / (1.0 + max(l, 0.0));
}

void main()
{
	// 5-tap Karis-weighted firefly-suppressing prefilter on half-res threshold pass
	vec2 tx = 0.5 / max(uScreenSize, vec2(1.0, 1.0));
	vec3 c0 = bloomPrefilter(texture2D(/* lod0 */gm_BaseTexture, vTexCoord).rgb);
	vec3 c1 = bloomPrefilter(texture2D(/* lod0 */gm_BaseTexture, clamp(vTexCoord + vec2(-tx.x, -tx.y), vec2(0.0), vec2(1.0))).rgb);
	vec3 c2 = bloomPrefilter(texture2D(/* lod0 */gm_BaseTexture, clamp(vTexCoord + vec2( tx.x, -tx.y), vec2(0.0), vec2(1.0))).rgb);
	vec3 c3 = bloomPrefilter(texture2D(/* lod0 */gm_BaseTexture, clamp(vTexCoord + vec2(-tx.x,  tx.y), vec2(0.0), vec2(1.0))).rgb);
	vec3 c4 = bloomPrefilter(texture2D(/* lod0 */gm_BaseTexture, clamp(vTexCoord + vec2( tx.x,  tx.y), vec2(0.0), vec2(1.0))).rgb);

	float w0 = bloomKaris(c0) * 0.40;
	float w1 = bloomKaris(c1) * 0.15;
	float w2 = bloomKaris(c2) * 0.15;
	float w3 = bloomKaris(c3) * 0.15;
	float w4 = bloomKaris(c4) * 0.15;
	vec3 outCol = (c0 * w0 + c1 * w1 + c2 * w2 + c3 * w3 + c4 * w4) / max(w0 + w1 + w2 + w3 + w4, 0.0001);
	gl_FragColor = vec4(max(outCol, vec3(0.0)), 1.0);
}
