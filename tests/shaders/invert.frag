#version 450

// A render target read back through a texture, inverted.

layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform sampler2D tex0;

void main()
{
    outColor = vec4(1.0 - texture(tex0, vUv).rgb, 1.0);
}
