// A batch binds its transform and one texture: no material, no camera.
@group(0) @binding(0) var<uniform> transform : mat4x4f;
@group(1) @binding(0) var colourMap : texture_2d<f32>;
@group(1) @binding(1) var colourSampler : sampler;

fn batchTransform() -> mat4x4f {
    return transform;
}
fn sampleAlbedo(uv : vec2f) -> vec4f {
    return textureSample(colourMap, colourSampler, uv);
}

// #include "batch.wgsl"
