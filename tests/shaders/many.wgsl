// Ten textures and six uniform buffers, each read.
// #include "transform.wgsl"

@group(0) @binding(0) var tex0 : texture_2d<f32>;
@group(0) @binding(1) var sam0 : sampler;
@group(0) @binding(2) var tex1 : texture_2d<f32>;
@group(0) @binding(3) var sam1 : sampler;
@group(0) @binding(4) var tex2 : texture_2d<f32>;
@group(0) @binding(5) var sam2 : sampler;
@group(0) @binding(6) var tex3 : texture_2d<f32>;
@group(0) @binding(7) var sam3 : sampler;
@group(0) @binding(8) var tex4 : texture_2d<f32>;
@group(0) @binding(9) var sam4 : sampler;
@group(0) @binding(10) var tex5 : texture_2d<f32>;
@group(0) @binding(11) var sam5 : sampler;
@group(0) @binding(12) var tex6 : texture_2d<f32>;
@group(0) @binding(13) var sam6 : sampler;
@group(0) @binding(14) var tex7 : texture_2d<f32>;
@group(0) @binding(15) var sam7 : sampler;
@group(0) @binding(16) var tex8 : texture_2d<f32>;
@group(0) @binding(17) var sam8 : sampler;
@group(0) @binding(18) var tex9 : texture_2d<f32>;
@group(0) @binding(19) var sam9 : sampler;
@group(1) @binding(0) var<uniform> b0 : vec4f;
@group(1) @binding(1) var<uniform> b1 : vec4f;
@group(1) @binding(2) var<uniform> b2 : vec4f;
@group(1) @binding(3) var<uniform> b3 : vec4f;
@group(1) @binding(4) var<uniform> b4 : vec4f;
@group(1) @binding(5) var<uniform> b5 : vec4f;

@fragment
fn fs_main(@location(0) uv : vec2f) -> @location(0) vec4f {
    var t = 0.0;
    t += textureSample(tex0, sam0, uv).r;
    t += textureSample(tex1, sam1, uv).r;
    t += textureSample(tex2, sam2, uv).r;
    t += textureSample(tex3, sam3, uv).r;
    t += textureSample(tex4, sam4, uv).r;
    t += textureSample(tex5, sam5, uv).r;
    t += textureSample(tex6, sam6, uv).r;
    t += textureSample(tex7, sam7, uv).r;
    t += textureSample(tex8, sam8, uv).r;
    t += textureSample(tex9, sam9, uv).r;
    return vec4f(t / 10.0, b0.x + b1.x + b2.x + b3.x + b4.x + b5.x, 0.0, 1.0);
}
