float2 DecodeScreenMotion(float2 encodedVelocity, float2 pixelInView, uint2 viewSize,
                          float deviceZ, float2 jitterNdc, row_major float4x4 clipToPrevClip) {
    float2 ndcToUv = float2(0.5,-0.5);
    if (encodedVelocity.x > 0) {
        float2 velocity = (encodedVelocity-32767.0/65535.0)/(0.499*0.5);
        return -velocity * abs(velocity) * 0.5 * ndcToUv;
    }
    float2 uv = (pixelInView+0.5) / viewSize - jitterNdc*ndcToUv;
    float4 previous = mul(float4((uv-0.5)/ndcToUv,deviceZ,1),clipToPrevClip);
    if (previous.w > 1e-8 && all(isfinite(previous)))
        return previous.xy/previous.w*ndcToUv + 0.5 - uv;
    return 0;
}
