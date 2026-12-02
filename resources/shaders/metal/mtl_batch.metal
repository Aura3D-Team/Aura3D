#include <metal_stdlib>

using namespace metal;

// Packed fields match gfx::BatchVertex; native float3 would add padding.
struct BatchVertex {
    packed_float3 pos;
    packed_float2 texCoord;
    packed_float4 color;
};

struct BatchUniforms {
    float4x4 transform;
};

struct BatchVertexOut {
    float4 position [[position]];
    float2 texCoord;
    float4 color;
};

vertex BatchVertexOut aura_vertex_batch(uint vertexId [[vertex_id]],
                                        const device BatchVertex* vertices [[buffer(0)]],
                                        constant BatchUniforms& batch [[buffer(1)]])
{
    const BatchVertex vertexIn = vertices[vertexId];
    BatchVertexOut out;
    out.position = batch.transform * float4(float3(vertexIn.pos), 1.0f);
    out.texCoord = float2(vertexIn.texCoord);
    out.color = float4(vertexIn.color);
    return out;
}

// Packed fields match gfx::Quad: 24 bytes, position then f16 size, sRGB8 colour, u16 uv.
struct Quad {
    packed_float2 position;
    uint size;
    uint color;
    packed_ushort4 uv;
};

// drawBatch()'s quad order: 0, 1, 2 then 2, 3, 0.
constant float2 kQuadCorners[6] = {float2(0, 0), float2(1, 0), float2(1, 1), float2(1, 1), float2(0, 1), float2(0, 0)};

// One gfx::Quad per instance, six vertices each. The decodes mirror resources/shaders/common/quad.glsl.
vertex BatchVertexOut aura_vertex_quad(uint vertexId [[vertex_id]],
                                       uint instanceId [[instance_id]],
                                       const device Quad* quads [[buffer(0)]],
                                       constant BatchUniforms& batch [[buffer(1)]])
{
    const Quad quad = quads[instanceId];
    const float2 corner = kQuadCorners[vertexId];
    const float2 size = float2(as_type<half2>(quad.size));

    // sRGB8 RGB, linear alpha.
    const float4 encoded = unpack_unorm4x8_to_float(quad.color);
    const float3 low = encoded.rgb / 12.92f;
    const float3 high = pow((encoded.rgb + 0.055f) / 1.055f, float3(2.4f));

    // u16 / 65536, with 65535 standing for 1.
    const ushort4 raw = ushort4(quad.uv);
    const float4 rect = select(float4(raw) / 65536.0f, float4(1.0f), raw == ushort4(65535));

    BatchVertexOut out;
    out.position = batch.transform * float4(float2(quad.position) + corner * size, 0.0f, 1.0f);
    out.texCoord = mix(rect.xy, rect.zw, corner);
    out.color = float4(select(high, low, encoded.rgb <= 0.04045f), encoded.a);
    return out;
}

fragment float4 aura_fragment_batch(BatchVertexOut in [[stage_in]],
                                    texture2d<float> albedo [[texture(0)]],
                                    sampler albedoSampler [[sampler(0)]])
{
    return albedo.sample(albedoSampler, in.texCoord) * in.color;
}
