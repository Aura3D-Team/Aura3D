#version 450

// benchmark_runtime's pipeline checks: a mesh drawn through constants alone.

layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec2 aUv;
layout(location = 2) in vec4 aColor;
layout(location = 3) in vec3 aNormal;

layout(push_constant) uniform Constants { mat4 viewProj; vec4 tint; };

layout(location = 0) out vec2 vUv;

void main()
{
    vUv = aUv;
    gl_Position = viewProj * vec4(aPosition, 1.0);
}
