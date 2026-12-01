varying vec2 vTexCoord;

uniform sampler2D uDepthBuffer;
uniform sampler2D uNormalBuffer;
uniform sampler2D uMaterialBuffer;

uniform vec2 uScreenSize;
uniform float uThickness;
uniform float uDepthSens;
uniform float uNormalSens;
uniform float uOpacity;
uniform int uDistFadeEnable;
uniform float uDistFade;
uniform vec4 uColor;

float unpackDepth(vec4 c)
{
	if (c.a < 0.99)
		return 1.0;
	return c.r + c.g / 255.0 + c.b / (255.0 * 255.0);
}

vec3 unpackNormal(vec4 c)
{
	return normalize(c.rgb * 2.0 - 1.0);
}

void main()
{
	vec4 base = texture2D(/* lod0 */gm_BaseTexture, vTexCoord);
	vec2 texel = (uThickness / max(uScreenSize, vec2(1.0, 1.0)));
	vec2 diag = texel * 0.70710678;
	
	// Per-object outline mask (.a = 1 for outline-enabled objects, 0 for ground/sky/disabled)
	vec2 uvL  = clamp(vTexCoord + vec2(-texel.x,  0.0),     vec2(0.0), vec2(1.0));
	vec2 uvR  = clamp(vTexCoord + vec2( texel.x,  0.0),     vec2(0.0), vec2(1.0));
	vec2 uvU  = clamp(vTexCoord + vec2( 0.0,     -texel.y), vec2(0.0), vec2(1.0));
	vec2 uvD  = clamp(vTexCoord + vec2( 0.0,      texel.y), vec2(0.0), vec2(1.0));
	vec2 uvTL = clamp(vTexCoord + vec2(-diag.x,  -diag.y),  vec2(0.0), vec2(1.0));
	vec2 uvTR = clamp(vTexCoord + vec2( diag.x,  -diag.y),  vec2(0.0), vec2(1.0));
	vec2 uvBL = clamp(vTexCoord + vec2(-diag.x,   diag.y),  vec2(0.0), vec2(1.0));
	vec2 uvBR = clamp(vTexCoord + vec2( diag.x,   diag.y),  vec2(0.0), vec2(1.0));
	
	float mC  = texture2D(/* lod0 */uMaterialBuffer, vTexCoord).a;
	float mL  = texture2D(/* lod0 */uMaterialBuffer, uvL).a;
	float mR  = texture2D(/* lod0 */uMaterialBuffer, uvR).a;
	float mU  = texture2D(/* lod0 */uMaterialBuffer, uvU).a;
	float mD  = texture2D(/* lod0 */uMaterialBuffer, uvD).a;
	float mTL = texture2D(/* lod0 */uMaterialBuffer, uvTL).a;
	float mTR = texture2D(/* lod0 */uMaterialBuffer, uvTR).a;
	float mBL = texture2D(/* lod0 */uMaterialBuffer, uvBL).a;
	float mBR = texture2D(/* lod0 */uMaterialBuffer, uvBR).a;
	
	float objMask = max(mC, max(max(max(mL, mR), max(mU, mD)), max(max(mTL, mTR), max(mBL, mBR))));
	if (objMask < 0.5)
	{
		gl_FragColor = base;
		return;
	}
	
	// 8-tap isotropic depth discontinuity (cardinal + diagonal Laplacian eliminates jagged 45-deg stair-stepping)
	float dC  = unpackDepth(texture2D(/* lod0 */uDepthBuffer, vTexCoord));
	float dL  = unpackDepth(texture2D(/* lod0 */uDepthBuffer, uvL));
	float dR  = unpackDepth(texture2D(/* lod0 */uDepthBuffer, uvR));
	float dU  = unpackDepth(texture2D(/* lod0 */uDepthBuffer, uvU));
	float dD  = unpackDepth(texture2D(/* lod0 */uDepthBuffer, uvD));
	float dTL = unpackDepth(texture2D(/* lod0 */uDepthBuffer, uvTL));
	float dTR = unpackDepth(texture2D(/* lod0 */uDepthBuffer, uvTR));
	float dBL = unpackDepth(texture2D(/* lod0 */uDepthBuffer, uvBL));
	float dBR = unpackDepth(texture2D(/* lod0 */uDepthBuffer, uvBR));
	
	vec3 nC  = unpackNormal(texture2D(/* lod0 */uNormalBuffer, vTexCoord));
	vec3 nL  = unpackNormal(texture2D(/* lod0 */uNormalBuffer, uvL));
	vec3 nR  = unpackNormal(texture2D(/* lod0 */uNormalBuffer, uvR));
	vec3 nU  = unpackNormal(texture2D(/* lod0 */uNormalBuffer, uvU));
	vec3 nD  = unpackNormal(texture2D(/* lod0 */uNormalBuffer, uvD));
	vec3 nTL = unpackNormal(texture2D(/* lod0 */uNormalBuffer, uvTL));
	vec3 nTR = unpackNormal(texture2D(/* lod0 */uNormalBuffer, uvTR));
	vec3 nBL = unpackNormal(texture2D(/* lod0 */uNormalBuffer, uvBL));
	vec3 nBR = unpackNormal(texture2D(/* lod0 */uNormalBuffer, uvBR));
	
	float lapCard = abs(dL + dR - 2.0 * dC) + abs(dU + dD - 2.0 * dC);
	float lapDiag = abs(dTL + dBR - 2.0 * dC) + abs(dTR + dBL - 2.0 * dC);
	float lapDepth = max(lapCard, lapDiag * 0.92);
	float grazeComp = clamp(abs(nC.z) * 2.2, 0.12, 1.0);
	float minD = min(dC, min(min(min(dL, dR), min(dU, dD)), min(min(dTL, dTR), min(dBL, dBR))));
	float depthEdge = smoothstep(0.0018, 0.0095, lapDepth * grazeComp * uDepthSens * (1.0 / max(0.035, minD)));
	
	// Full 8-tap Sobel + Roberts-Cross normal crease detection (clean diagonal inner ink lines!)
	vec3 nGradX = (nTR + 2.0 * nR + nBR) - (nTL + 2.0 * nL + nBL);
	vec3 nGradY = (nBL + 2.0 * nD + nBR) - (nTL + 2.0 * nU + nTR);
	float sobelN = sqrt(dot(nGradX, nGradX) + dot(nGradY, nGradY)) * 0.35;
	float robertsN = (length(nTL - nBR) + length(nTR - nBL)) * 0.55;
	float normalEdge = smoothstep(0.42, 1.05, max(sobelN, robertsN) * uNormalSens) * mC;
	
	// Optional smooth distance fade
	float distFade = 1.0;
	if (uDistFadeEnable > 0 && uDistFade > 0.001)
	{
		float startD = clamp(1.0 - uDistFade, 0.02, 0.97);
		distFade = 1.0 - smoothstep(startD, 0.995, minD);
	}
	
	// Outer silhouette gets crisp full ink color; inner normal creases blend slightly with darkened albedo for hand-drawn anime ink look
	float silAmt = clamp(depthEdge * distFade * uOpacity, 0.0, 1.0);
	float creaseAmt = clamp(normalEdge * distFade * uOpacity * 0.85, 0.0, 1.0);
	vec3 creaseCol = mix(base.rgb * 0.22, uColor.rgb, 0.78);
	vec3 inked = mix(base.rgb, creaseCol, creaseAmt);
	inked = mix(inked, uColor.rgb, silAmt);
	gl_FragColor = vec4(inked, base.a);
}
