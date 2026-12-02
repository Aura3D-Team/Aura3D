#version 450
#extension GL_GOOGLE_include_directive : require

// One gfx::Quad per instance; six vertices make its two triangles.
layout(location = 0) in vec2 inPosition;
layout(location = 1) in vec2 inSize;
layout(location = 2) in vec4 inColor;
layout(location = 3) in uvec4 inTexRect;

layout(location = 0) out vec2 fragTexCoord;
layout(location = 1) out vec4 fragColor;
layout(location = 2) flat out uint fragTextureIndex;

layout(push_constant) uniform Batch {
    mat4 transform;
    uint textureIndex;
} batch;

#include "quad.glsl"

void main()
{
    const vec2 corner = kQuadCorners[gl_VertexIndex];
    gl_Position = batch.transform * vec4(inPosition + corner * inSize, 0.0, 1.0);
    vec4 rect = quadUv(inTexRect);
    fragTexCoord = mix(rect.xy, rect.zw, corner);
    fragColor = quadColor(inColor);
    fragTextureIndex = batch.textureIndex;
}
