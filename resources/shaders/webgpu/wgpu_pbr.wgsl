// Metallic-roughness shading for the WebGPU scene shader: common/pbr.glsl in WGSL, term for term, so a scene looks the
// same on Vulkan and here. The engine puts this file in front of wgpu_shader3d.wgsl, since WGSL has no #include.
//
// WGSL:         https://www.w3.org/TR/WGSL/
// The BRDF:     https://google.github.io/filament/Filament.md.html#materialsystem/specularbrdf
// Point lights: https://google.github.io/filament/Filament.md.html#lighting/directlighting/punctuallights

const kNormalMap : u32 = 1u;
const kMetallicRoughnessMap : u32 = 2u;
const kEmissiveMap : u32 = 4u;
const kPi : f32 = 3.14159265;
// aura3d::gfx::LightType, as LightingUBO::GpuLight::params.y carries it.
const kLightDirectional : f32 = 0.0;
const kLightAmbient : f32 = 3.0;
const kMaxLights : u32 = 8u;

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

@group(0) @binding(1) var<uniform> lighting : Lighting;

struct Surface {
    albedo : vec3f,
    normal : vec3f,
    view : vec3f, // towards the camera
    position : vec3f,
    roughness : f32,
    metallic : f32,
}

// Tangent frame from screen-space derivatives, so meshes need no tangents. A glTF (OpenGL) normal map's +Y points up
// the image, against +v, hence the negated bitangent. WGSL wants derivatives in uniform control flow, which a branch
// on a uniform buffer is: https://www.w3.org/TR/WGSL/#uniformity
fn perturbNormal(n : vec3f, p : vec3f, uv : vec2f, texel : vec3f) -> vec3f {
    let dp1 = dpdx(p);
    // Framebuffer y runs down here and dpdy with it, as on Vulkan; the frame below cancels the sign either way.
    let dp2 = dpdy(p);
    let duv1 = dpdx(uv);
    let duv2 = dpdy(uv);
    let dp2perp = cross(dp2, n);
    let dp1perp = cross(n, dp1);
    let t = dp2perp * duv1.x + dp1perp * duv2.x;
    let b = dp2perp * duv1.y + dp1perp * duv2.y;
    let scale = inverseSqrt(max(max(dot(t, t), dot(b, b)), 1e-20));
    return normalize(mat3x3f(t * scale, -b * scale, n) * (texel * 2.0 - 1.0));
}

// GGX distribution, height-correlated Smith visibility, Schlick Fresnel.
fn brdf(s : Surface, toLight : vec3f, radiance : vec3f) -> vec3f {
    let nDotL = dot(s.normal, toLight);
    if (nDotL <= 0.0) {
        return vec3f(0.0);
    }
    let h = normalize(toLight + s.view);
    let nDotV = max(dot(s.normal, s.view), 1e-4);
    let nDotH = max(dot(s.normal, h), 0.0);
    let vDotH = max(dot(s.view, h), 0.0);
    let alpha = max(s.roughness * s.roughness, 2e-3);
    let a2 = alpha * alpha;
    let d = nDotH * nDotH * (a2 - 1.0) + 1.0;
    let distribution = a2 / (kPi * d * d);
    let gv = nDotL * sqrt(nDotV * nDotV * (1.0 - a2) + a2);
    let gl = nDotV * sqrt(nDotL * nDotL * (1.0 - a2) + a2);
    let visibility = 0.5 / max(gv + gl, 1e-6);
    let f0 = mix(vec3f(0.04), s.albedo, s.metallic);
    // Clamped: pow() of a negative base is undefined, and rounding can take vDotH a hair past 1.
    let fresnel = f0 + (1.0 - f0) * pow(max(1.0 - vDotH, 0.0), 5.0);
    let diffuse = (1.0 - fresnel) * (1.0 - s.metallic) * s.albedo / kPi;
    return (diffuse + fresnel * distribution * visibility) * radiance * nDotL;
}

// Radiance times pi: intensity 1 lights a matte, non-metallic surface as the Lambert shaders did.
fn shadeDirectional(s : Surface, direction : vec3f, radiance : vec3f) -> vec3f {
    return brdf(s, normalize(-direction), radiance * kPi);
}

// Takes the light by index: one copied out of the buffer would cost a round trip through memory.
fn shadePunctual(s : Surface, index : u32) -> vec3f {
    let light = &lighting.lights[index];
    let offset = light.positionRange.xyz - s.position;
    let distance2 = max(dot(offset, offset), 1e-4);
    let toLight = offset * inverseSqrt(distance2);
    // Inverse square, windowed to reach zero at the range.
    let ratio = distance2 / (light.positionRange.w * light.positionRange.w);
    let window = clamp(1.0 - ratio * ratio, 0.0, 1.0);
    var attenuation = window * window / distance2;
    let cosOuter = light.directionCosOuter.w;
    if (cosOuter > -1.0) {
        attenuation *= smoothstep(cosOuter, max(light.params.x, cosOuter + 1e-4),
                                  dot(-toLight, light.directionCosOuter.xyz));
    }
    return brdf(s, toLight, light.colorIntensity.rgb * light.colorIntensity.a * kPi * attenuation);
}

// Every light in the lighting block, in its order, so a scene sums the same way on every GPU backend.
fn shadeLights(s : Surface) -> vec3f {
    var colour = vec3f(0.0);
    for (var i = 0u; i < min(lighting.count, kMaxLights); i++) {
        let light = &lighting.lights[i];
        let radiance = light.colorIntensity.rgb * light.colorIntensity.a;
        if (light.params.y == kLightDirectional) {
            colour += shadeDirectional(s, light.directionCosOuter.xyz, radiance);
        } else if (light.params.y == kLightAmbient) {
            colour += radiance * s.albedo;
        } else {
            colour += shadePunctual(s, i);
        }
    }
    return colour;
}
