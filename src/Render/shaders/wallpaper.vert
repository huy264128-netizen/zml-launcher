#version 440
layout(location = 0) out vec2 uv;
layout(std140, binding = 0) uniform Scene {
    vec4 viewport;
    vec4 crop;
    vec4 panels[7];
    vec4 radii[2];
    vec4 sky;
    vec4 background;
} scene;

void main() {
    // Full-screen triangle. uv starts at the top left on every backend.
    uv = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4((uv * 2.0 - 1.0) * vec2(1.0, scene.viewport.z), 0.0, 1.0);
}
