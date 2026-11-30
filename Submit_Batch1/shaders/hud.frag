#version 330 core
in vec2 vUV;
in vec2 vPixel;
uniform vec3 uColor;
uniform float uBorder;      // >0 表示画带边框的条
uniform int uClipMode;      // 1=圆形裁剪，0=不裁剪
uniform vec4 uClipCircle;   // x, y, 半径, 保留
out vec4 FragColor;

void main()
{
    if (uClipMode == 1 && distance(vPixel, uClipCircle.xy) > uClipCircle.z)
        discard;

    vec3 color = uColor;
    if (uBorder > 0.5)
    {
        vec2 edge = min(vUV, 1.0 - vUV);
        if (edge.x < 0.04 || edge.y < 0.10)
            color = color * 0.45;
    }
    FragColor = vec4(color, 1.0);
}
