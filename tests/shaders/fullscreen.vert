#version 450

// No vertex input: one triangle covering the target, from the vertex index.

layout(location = 0) out vec2 vUv;

void main()
{
    vec2 corner = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
    vUv = vec2(corner.x, 1.0 - corner.y);
    gl_Position = vec4(corner.x * 2.0 - 1.0, corner.y * 2.0 - 1.0, 0.0, 1.0);
}
