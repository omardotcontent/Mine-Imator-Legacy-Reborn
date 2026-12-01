/// shader_high_ssgi_apply
/// @desc Multiplies denoised SSGI irradiance by true full-res scene diffuse albedo (zero milky haze!)

varying vec2 vTexCoord;

uniform sampler2D uGiBuffer;
uniform sampler2D uAlbedoBuffer;
uniform sampler2D uDepthBuffer;
uniform sampler2D uMaterialBuffer;

void main()
{
	vec4 baseCol = texture2D(/* lod0 */gm_BaseTexture, vTexCoord);
	vec4 depthTex = texture2D(/* lod0 */uDepthBuffer, vTexCoord);
	if (depthTex.a < 0.99)
	{
		gl_FragColor = baseCol;
		return;
	}

	vec4 matTex = texture2D(/* lod0 */uMaterialBuffer, vTexCoord);
	float brMask = matTex.r;
	float isWater = matTex.b;
	if (brMask <= 0.01 || isWater > 0.5)
	{
		gl_FragColor = baseCol;
		return;
	}

	vec3 giIrradiance = max(texture2D(/* lod0 */uGiBuffer, vTexCoord).rgb, vec3(0.0));
	vec3 albedo = clamp(texture2D(/* lod0 */uAlbedoBuffer, vTexCoord).rgb, vec3(0.0), vec3(1.0));

	// Physically accurate diffuse bounce: L_out = L_direct + albedo * E_indirect
	vec3 outCol = baseCol.rgb + albedo * giIrradiance * brMask;
	gl_FragColor = vec4(max(outCol, vec3(0.0)), baseCol.a);
}
