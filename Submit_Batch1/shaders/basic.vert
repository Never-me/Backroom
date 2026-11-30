#version 330 core
layout (location = 0) in vec3 aPos;
layout (location = 1) in vec2 aUV;
layout (location = 2) in float aType;

uniform mat4 view;
uniform mat4 projection;
uniform vec3 uAnomalyPos;
uniform float uAnomalyAlpha;

out vec3 vWorldPos;
out vec2 vUV;
out float vType;

void main()
{
    vec3 worldPos = aPos;
    if (aType > 4.5)
        worldPos = aPos + uAnomalyPos;

    vWorldPos = worldPos;
    vUV = aUV;
    vType = aType;
    gl_Position = projection * view * vec4(worldPos, 1.0);
}
