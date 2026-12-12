struct Input { float2 xy : POSITION; };
[shader("vertex")]
float4 vert(Input v) : SV_POSITION { return float4(v.xy, 0, 1); }
[shader("fragment")]
float4 frag() : SV_TARGET0 { return float4(0, 1, 0, 1); }
