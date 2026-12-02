#version 330 core

// One gfx::Quad per instance; six vertices make its two triangles.
layout(location = 0) in vec2 inPosition;
layout(location = 1) in vec2 inSize;
layout(location = 2) in vec4 inColor;
layout(location = 3) in uvec4 inTexRect;

out vec2 fragTexCoord;
out vec4 fragColor;

uniform mat4 uTransform;

#include "quad.glsl"

void main()
{
    vec2 corner = kQuadCorners[gl_VertexID];
    gl_Position = uTransform * vec4(inPosition + corner * inSize, 0.0, 1.0);
    vec4 rect = quadUv(inTexRect);
    fragTexCoord = mix(rect.xy, rect.zw, corner);
    fragColor = quadColor(inColor);
}
