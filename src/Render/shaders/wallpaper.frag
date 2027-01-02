#version 440
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 fragColor;
layout(std140, binding = 0) uniform Scene {
    vec4 viewport;
    vec4 crop;
    vec4 panels[7];
    vec4 radii[2];
    vec4 sky;
    vec4 background;
} scene;
layout(binding = 1) uniform sampler2D wallpaper;

float panelDistance(vec2 pos, vec4 box, float radius) {
    if (box.z <= 0.0) return 1.0;
    vec2 halfSize = box.zw * 0.5;
    radius = min(radius, min(halfSize.x, halfSize.y));
    vec2 q = abs(pos - box.xy - halfSize) - halfSize + radius;
    return length(max(q, vec2(0.0))) + min(max(q.x, q.y), 0.0) - radius;
}

vec3 liquid(vec2 pos, vec4 box, float d) {
    vec2 local = (pos - box.xy) / box.zw;
    float depth = min(8.0, min(box.z, box.w) * 0.5);
    float t = clamp(1.0 + d / depth, 0.0, 1.0);
    vec2 zoom = 1.025 + 3.0 * depth * t * t / box.zw;
    vec2 samplePos = box.xy + box.zw * (0.5 + (local - 0.5) / zoom);
    vec2 coord = samplePos / scene.viewport.xy * scene.crop.xy + scene.crop.zw;
    vec3 glass = textureLod(wallpaper, coord, max(0.0, scene.viewport.w - 3.32)).rgb;
    float rim = smoothstep(-2.0, -0.4, d);
    float light = 0.18 + 0.58 * abs(local.x + local.y - 1.0);
    return mix(glass, vec3(1.0), rim * light);
}

vec3 frost(vec2 coord) {
    // Share the wallpaper mip chain. A separable 1:2:1 tent on a coarse
    // level avoids a full-resolution blur pass for each panel.
    vec2 stepUV = scene.crop.xy * 18.0 / scene.viewport.xy;
    float lod = scene.viewport.w;
    vec3 sum = vec3(0.0);
    for (int i = -1; i <= 1; ++i)
        for (int j = -1; j <= 1; ++j) {
            float weight = float((2 - abs(i)) * (2 - abs(j)));
            sum += weight * textureLod(wallpaper, coord + vec2(i,j) * stepUV, lod).rgb;
        }
    return sum / 16.0;
}

void main() {
    vec2 pos = uv * scene.viewport.xy;
    vec2 coord = uv * scene.crop.xy + scene.crop.zw;
    vec3 color = textureLod(wallpaper, coord, 0.0).rgb;
    if (scene.background.y > 0.0) {
        fragColor = vec4(color, scene.background.x);
        return;
    }
    if (scene.radii[1].w > 0.0) {
        // The last overlapping panel is in front, as in the painter path.
        for (int i = -1; i < 7; ++i) {
            vec4 box = vec4(0.0, 0.0, scene.viewport.x, scene.sky.a);
            float radius = 0.0;
            if (i >= 0) {
                box = scene.panels[i];
                radius = scene.radii[i / 4][i % 4];
            }
            float d = panelDistance(pos, box, radius);
            if (d < 0.6 && box.w > 0.0)
                color = mix(color, liquid(pos, box, d), 1.0 - smoothstep(-0.6, 0.6, d));
        }
    } else if (scene.sky.a > 0.0) {
        float distanceToPanel = 1.0;
        for (int i = 0; i < 7; ++i)
            distanceToPanel = min(distanceToPanel, panelDistance(pos, scene.panels[i], scene.radii[i / 4][i % 4]));
        float mask = 1.0 - smoothstep(-0.6, 0.6, distanceToPanel);
        mask = max(mask, 1.0 - smoothstep(0.0, scene.sky.a, pos.y));
        if (mask > 0.0) color = mix(color, frost(coord), mask);
    }
    color = mix(color, scene.sky.rgb, 0.80 * max(1.0 - uv.y / 0.13, 0.0));
    float dark = clamp((uv.y - 0.46) / 0.36, 0.0, 1.0);
    float bottom = max((uv.y - 0.82) / 0.18, 0.0);
    color = mix(color, vec3(0.0196, 0.0627, 0.1137), dark * 0.667 + bottom * 0.255);
    fragColor = vec4(color, scene.background.x);
}
