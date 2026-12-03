// R554 CHAR ALBEDO FLOOR. Runs right after the RR guide pass, with the same
// root signature and descriptor table (registers match rr_live_guides.hlsl).
// RR divides the lighting by the diffuse albedo guide and multiplies it back
// after denoising. On characters the guide is the base-texture replay, which has
// near-black texels and near-zero channels (hair strand edges, partial hair
// blended with the F0 material value, dark skin detail); those pixels blow up
// into red, white and green speckles. Raising dark values only changes the
// domain RR denoises in (the division and multiplication cancel). No history.
Texture2D<float4> TexturedCharacterAlbedo : register(t4);
RWTexture2D<float4> DiffuseGuide : register(u1);
cbuffer GuideConstants : register(b0) {
    uint InvertSmoothness; uint GuideFlags; uint Width; uint Height;
    float ProjectionX; float ProjectionY; float FloorValue; float ReservedY;
};
[numthreads(16,16,1)]
void FloorCharacterAlbedo(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= Width || tid.y >= Height) return;
    const float3 replay = TexturedCharacterAlbedo.Load(int3(tid.xy, 0)).rgb;
    // Same coverage rule as ControlCharacterAlbedoValid: uncovered pixels are RGB=-1.
    if (!(all(replay >= 0.0f) && all(replay <= 1.0f))) return;
    float4 guide = DiffuseGuide[tid.xy];
    const float peak = max(guide.r, max(guide.g, guide.b));
    const float level = max(peak, FloorValue);
    guide.rgb = max(guide.rgb, max(FloorValue, 0.35f * level).xxx);
    DiffuseGuide[tid.xy] = guide;
}
