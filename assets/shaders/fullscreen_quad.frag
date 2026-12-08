#version 460 core

in vec2 vTexCoord;
out vec4 FragColor;

uniform sampler2D uFrameTexture;
uniform int uHasVideoFrame;
uniform int uShowGrid;
uniform int uFitToWindow;
uniform vec2 uResolution;
uniform vec2 uVideoSize;
uniform vec4 uClearColor;
uniform float uTime;

vec2 computeLetterboxedUV(vec2 uv, vec2 viewportSize, vec2 contentSize) {
    if (contentSize.x <= 0.0 || contentSize.y <= 0.0 || viewportSize.x <= 0.0 || viewportSize.y <= 0.0) {
        return uv;
    }
    float viewportAspect = viewportSize.x / viewportSize.y;
    float contentAspect = contentSize.x / contentSize.y;
    vec2 scale = vec2(1.0);
    if (viewportAspect > contentAspect) {
        scale.x = viewportAspect / contentAspect;
    } else {
        scale.y = contentAspect / viewportAspect;
    }
    return (uv - 0.5) * scale + 0.5;
}

vec2 computeNativePixelUV(vec2 uv, vec2 viewportSize, vec2 contentSize) {
    if (contentSize.x <= 0.0 || contentSize.y <= 0.0 || viewportSize.x <= 0.0 || viewportSize.y <= 0.0) {
        return uv;
    }
    vec2 scale = viewportSize / contentSize;
    return (uv - 0.5) * scale + 0.5;
}

void main() {
    if (uHasVideoFrame != 0) {
        vec2 flippedUV = vec2(vTexCoord.x, 1.0 - vTexCoord.y);
        vec2 mapped = (uFitToWindow != 0)
            ? computeLetterboxedUV(flippedUV, uResolution, uVideoSize)
            : computeNativePixelUV(flippedUV, uResolution, uVideoSize);
        if (mapped.x < 0.0 || mapped.x > 1.0 || mapped.y < 0.0 || mapped.y > 1.0) {
            FragColor = uClearColor;
            return;
        }
        FragColor = texture(uFrameTexture, mapped);
        return;
    }

    // Industrial dark studio grid (#080908 canvas with ultra-subtle #303329 hairlines) when no video is loaded
    vec3 base = uClearColor.rgb;
    if (uShowGrid != 0) {
        vec2 px = vTexCoord * uResolution;
        float minorLine = max(step(mod(px.x, 36.0), 1.0), step(mod(px.y, 36.0), 1.0));
        float majorLine = max(step(mod(px.x, 144.0), 1.0), step(mod(px.y, 144.0), 1.0));
        base += vec3(0.015, 0.017, 0.013) * minorLine;
        base += vec3(0.030, 0.034, 0.025) * majorLine;

        // Subtle intersection cross ticks at 144px grid junctions
        vec2 cellPos = mod(px, 144.0);
        float crossTick = (cellPos.x <= 5.0 && cellPos.y <= 1.0) || (cellPos.y <= 5.0 && cellPos.x <= 1.0) ? 1.0 : 0.0;
        base += vec3(0.055, 0.062, 0.032) * crossTick;
    }
    FragColor = vec4(base, 1.0);
}
