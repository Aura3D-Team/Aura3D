// gfx::Quad expansion for vk_quad.vert and gl_quad.vert. GLSL 3.30, like pbr.glsl.

// drawBatch()'s quad order: 0, 1, 2 then 2, 3, 0.
const vec2 kQuadCorners[6] = vec2[](vec2(0, 0), vec2(1, 0), vec2(1, 1), vec2(1, 1), vec2(0, 1), vec2(0, 0));

// Quad::uv, as gfx::packUv() writes it: u16 / 65536, with 65535 standing for 1.
vec4 quadUv(uvec4 raw)
{
    return mix(vec4(raw) / 65536.0, vec4(1.0), equal(raw, uvec4(65535u)));
}

// Quad::color stores sRGB8 RGB, so dark shades keep their precision; blending stays linear.
vec4 quadColor(vec4 encoded)
{
    vec3 low = encoded.rgb / 12.92;
    vec3 high = pow((encoded.rgb + 0.055) / 1.055, vec3(2.4));
    return vec4(mix(low, high, step(vec3(0.04045), encoded.rgb)), encoded.a);
}
