// Group 0: what every draw of a frame shares. GpuRenderer writes both blocks, each time the camera or a light changes.

struct Camera {
    viewProj : mat4x4f,
    position : vec4f,
}

struct GpuLight {
    positionRange : vec4f,
    colorIntensity : vec4f,
    directionCosOuter : vec4f,
    params : vec4f, // x cos(inner), y the LightType
}

// Mirrors aura3d::gfx::LightingUBO.
struct Lighting {
    count : u32,
    pad0 : u32,
    pad1 : u32,
    pad2 : u32,
    lights : array<GpuLight, 8>,
}

@group(0) @binding(0) var<uniform> camera : Camera;
@group(0) @binding(1) var<uniform> lighting : Lighting;
