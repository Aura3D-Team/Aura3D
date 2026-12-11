#version 450

// Far more bindings than a fixed cap would have allowed: ten textures and six uniform blocks, each read, so
// every one of them has to arrive. Red is the textures' mean, green the blocks' sum.

layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform sampler2D tex0;
layout(set = 0, binding = 1) uniform sampler2D tex1;
layout(set = 0, binding = 2) uniform sampler2D tex2;
layout(set = 0, binding = 3) uniform sampler2D tex3;
layout(set = 0, binding = 4) uniform sampler2D tex4;
layout(set = 0, binding = 5) uniform sampler2D tex5;
layout(set = 0, binding = 6) uniform sampler2D tex6;
layout(set = 0, binding = 7) uniform sampler2D tex7;
layout(set = 0, binding = 8) uniform sampler2D tex8;
layout(set = 0, binding = 9) uniform sampler2D tex9;
layout(std140, set = 1, binding = 0) uniform Buffer0 { vec4 b0; };
layout(std140, set = 1, binding = 1) uniform Buffer1 { vec4 b1; };
layout(std140, set = 1, binding = 2) uniform Buffer2 { vec4 b2; };
layout(std140, set = 1, binding = 3) uniform Buffer3 { vec4 b3; };
layout(std140, set = 1, binding = 4) uniform Buffer4 { vec4 b4; };
layout(std140, set = 1, binding = 5) uniform Buffer5 { vec4 b5; };

void main()
{
    float t = texture(tex0, vUv).r + texture(tex1, vUv).r + texture(tex2, vUv).r + texture(tex3, vUv).r +
              texture(tex4, vUv).r + texture(tex5, vUv).r + texture(tex6, vUv).r + texture(tex7, vUv).r +
              texture(tex8, vUv).r + texture(tex9, vUv).r;
    outColor = vec4(t / 10.0, b0.x + b1.x + b2.x + b3.x + b4.x + b5.x, 0.0, 1.0);
}
