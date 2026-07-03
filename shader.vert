#version 450

layout(set = 0, binding = 0) uniform UBO_Global {
    mat4 proj;
    mat4 view;
    vec3 sun_dir;
    vec3 sun_col;
    vec3 sky_col;
    float fog_start;
    float fog_end;
    float time;
} ubo_global;

layout(location = 0) in vec3 inPosition;
layout(location = 0) out vec3 fragColor;

void main() {
    glPosition = proj * view * inPosition;
    fragColor = vec3(1.0);
}
