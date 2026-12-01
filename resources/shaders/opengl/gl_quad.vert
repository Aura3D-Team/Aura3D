#version 330 core

// One gfx::Quad per instance; six vertices make its two triangles, in drawBatch()'s corner order.
layout(location = 0) in vec2 inPosition;
layout(location = 1) in vec2 inSize;
layout(location = 2) in vec4 inColor;
layout(location = 3) in vec4 inTexRect;

out vec2 fragTexCoord;
out vec4 fragColor;

uniform mat4 uTransform;

const vec2 kCorners[6] = vec2[](vec2(0, 0), vec2(1, 0), vec2(1, 1), vec2(1, 1), vec2(0, 1), vec2(0, 0));

void main()
{
    vec2 corner = kCorners[gl_VertexID];
    gl_Position = uTransform * vec4(inPosition + corner * inSize, 0.0, 1.0);
    fragTexCoord = mix(inTexRect.xy, inTexRect.zw, corner);
    fragColor = inColor;
}
