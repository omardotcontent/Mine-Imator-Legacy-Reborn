uniform sampler2D uTexture; // static

varying vec4 vColor;
varying vec2 vTexCoord;

void main()
{
	vec4 base = vColor * texture2D(uTexture, vTexCoord);
	// Only semi-transparent stained glass / colored translucent pixels filter sunlight
	if (base.a < 0.05 || base.a > 0.96)
		discard;
	
	// Beer-Lambert chroma-preserving optical transmission so stained glass casts rich jewel-toned light
	float luma = dot(base.rgb, vec3(0.2126, 0.7152, 0.0722));
	vec3 vivid = clamp(mix(vec3(luma), base.rgb, 1.45), vec3(0.02), vec3(1.0));
	float optDepth = clamp(base.a * 1.35, 0.10, 1.0);
	vec3 transmitted = pow(vivid, vec3(0.55 + 0.85 * optDepth));
	vec3 filterCol = mix(vec3(1.0), clamp(transmitted * 1.18, vec3(0.02), vec3(1.0)), clamp(base.a * 1.25, 0.0, 1.0));
	gl_FragColor = vec4(filterCol, 1.0);
}
