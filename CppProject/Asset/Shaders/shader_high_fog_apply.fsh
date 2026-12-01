uniform sampler2D uFogBuffer;
uniform vec4 uFogColor;
uniform float uFogScatter;
uniform vec4 uFogScatterColor;
uniform int uHeightFogEnable;
uniform vec4 uHeightFogColor;

varying vec2 vTexCoord;

void main()
{
	vec3 fogData = texture2D(/* lod0 */uFogBuffer, vTexCoord).rgb;
	float distFog = fogData.r;
	float heightMist = (uHeightFogEnable > 0) ? fogData.g : 0.0;
	float sunScatter = fogData.b;
	
	// Dual-stage in-scattering: smooth tint shift + warm forward-scatter HDR glow
	float scatterAmt = clamp(sunScatter * uFogScatter, 0.0, 1.5);
	float scatterMix = clamp(scatterAmt * 0.85, 0.0, 1.0);
	float scatterGlow = max(0.0, scatterAmt - 0.35) * 0.45;
	
	vec3 distCol = mix(uFogColor.rgb, uFogScatterColor.rgb, scatterMix) + uFogScatterColor.rgb * (scatterGlow * distFog);
	vec3 mistCol = mix(uHeightFogColor.rgb, uFogScatterColor.rgb, clamp(scatterMix * 0.75, 0.0, 1.0)) + uFogScatterColor.rgb * (scatterGlow * 0.65 * heightMist);
	
	float totalAlpha = clamp(1.0 - (1.0 - distFog) * (1.0 - heightMist), 0.0, 1.0);
	float mistShare = (distFog + heightMist > 0.0001) ? (heightMist / (distFog + heightMist)) : 0.0;
	vec3 finalCol = mix(distCol, mistCol, mistShare);
	
	gl_FragColor = vec4(max(finalCol, vec3(0.0)), totalAlpha);
}
