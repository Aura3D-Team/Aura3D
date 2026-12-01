#version 450

// One gfx::Quad per instance; six vertices make its two triangles.
layout(location = 0) in vec2 inPosition;
layout(location = 1) in vec2 inSize;
layout(location = 2) in vec4 inColor;
layout(location = 3) in vec4 inTexRect;

layout(location = 0) out vec2 fragTexCoord;
layout(location = 1) out vec4 fragColor;
layout(location = 2) flat out uint fragTextureIndex;

layout(push_constant) uniform Batch {
    mat4 transform;
    uint textureIndex;
} batch;

// The corners in drawBatch()'s quad order: 0, 1, 2 then 2, 3, 0.
const vec2 kCorners[6] = vec2[](vec2(0, 0), vec2(1, 0), vec2(1, 1), vec2(1, 1), vec2(0, 1), vec2(0, 0));

void main()
{
    const vec2 corner = kCorners[gl_VertexIndex];
    gl_Position = batch.transform * vec4(inPosition + corner * inSize, 0.0, 1.0);
    fragTexCoord = mix(inTexRect.xy, inTexRect.zw, corner);
    fragColor = inColor;
    fragTextureIndex = batch.textureIndex;
}
