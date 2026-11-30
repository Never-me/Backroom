#version 330 core
layout (location = 0) in vec2 aPos;
uniform mat4 uProjection;
uniform vec4 uRect;    // 中心 x, 中心 y, 宽, 高（屏幕像素）
uniform float uAngle;  // 矩形绕中心旋转角度（弧度）
out vec2 vUV;
out vec2 vPixel;

void main()
{
    vUV = aPos;

    vec2 local = (aPos - 0.5) * uRect.zw;
    float c = cos(uAngle);
    float s = sin(uAngle);
    vec2 rotated = vec2(local.x * c - local.y * s,
                        local.x * s + local.y * c);

    vec2 pixelPos = uRect.xy + rotated;
    vPixel = pixelPos;
    gl_Position = uProjection * vec4(pixelPos, 0.0, 1.0);
}
