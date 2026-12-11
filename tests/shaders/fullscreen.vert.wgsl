// No vertex input: one triangle covering the target, from the vertex index.
struct Out {
    @builtin(position) position : vec4f,
    @location(0) uv : vec2f,
}

@vertex
fn vs_main(@builtin(vertex_index) index : u32) -> Out {
    let corner = vec2f(f32((index << 1u) & 2u), f32(index & 2u));
    return Out(vec4f(corner * 2.0 - 1.0, 0.0, 1.0), vec2f(corner.x, 1.0 - corner.y));
}
