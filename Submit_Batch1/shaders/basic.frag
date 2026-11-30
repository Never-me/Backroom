#version 330 core
in vec3 vWorldPos;
in vec2 vUV;
in float vType;

out vec4 FragColor;

uniform vec3 uCameraPos;
uniform vec3 uLightPos[9];
uniform int uLightCount;
uniform float uTime;
uniform vec2 uResolution;
uniform float uAnomalyAlpha;
uniform vec4 uDragTrail[6];   // x1,z1,x2,z2
uniform int uDragCount;

float hash21(vec2 p)
{
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}

float valueNoise(vec2 p)
{
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    float a = hash21(i);
    float b = hash21(i + vec2(1.0, 0.0));
    float c = hash21(i + vec2(0.0, 1.0));
    float d = hash21(i + vec2(1.0, 1.0));
    return mix(mix(a, b, u.x), mix(c, d, u.x), u.y);
}

float fbm(vec2 p)
{
    float v = 0.0;
    float a = 0.5;
    for (int i = 0; i < 4; i++)
    {
        v += a * valueNoise(p);
        p *= 2.0;
        a *= 0.5;
    }
    return v;
}

const vec3 FOG_COLOR = vec3(0.10, 0.085, 0.055);

float dragTrailMask(vec2 p, vec4 tr, float seed)
{
    vec2 a = tr.xy;
    vec2 b = tr.zw;
    vec2 pa = p - a;
    vec2 ba = b - a;
    float t = clamp(dot(pa, ba) / max(dot(ba, ba), 0.001), 0.0, 1.0);
    float d = length(pa - ba * t);

    float width = 0.58 + 0.14 * valueNoise(vec2(t * 4.0, seed));
    float worn = 1.0 - smoothstep(width * 0.45, width, d);
    float rails = 1.0 - smoothstep(0.08, 0.20, abs(d - 0.26));
    float broken = 0.66 + 0.34 * smoothstep(0.20, 0.68, valueNoise(vec2(t * 8.0, seed * 2.0)));
    return max(worn * 0.34, rails * 0.95) * broken;
}

float hash11(float n)
{
    return fract(sin(n * 12.9898) * 43758.5453);
}

// 局部灯管迟滞：渐变暗下去再亮回来， never full-screen
float outageFactor(float seed)
{
    float t = fract(uTime * 0.07 + seed);
    return smoothstep(0.02, 0.05, t) * (1.0 - smoothstep(0.10, 0.14, t));
}

void main()
{
    vec3 base;
    float emit = 0.0;

    if (vType < 0.5)
    {
        // Carpet: fbm patches + fine grain, world-space UV
        float n = fbm(vUV * 1.2);
        float grain = valueNoise(vUV * 9.0);
        base = mix(vec3(0.40, 0.34, 0.18), vec3(0.68, 0.60, 0.36), clamp(n * 0.8 + grain * 0.2, 0.0, 1.0));

        // Procedural drag marks on real corridors: no texture file involved
        float drag = 0.0;
        for (int k = 0; k < 6; k++)
        {
            if (k >= uDragCount) break;
            drag = max(drag, dragTrailMask(vUV, uDragTrail[k], float(k) + 1.0));
        }
        base = mix(base, vec3(0.14, 0.12, 0.08), clamp(drag, 0.0, 1.0) * 0.92);
    }
    else if (vType < 1.5)
    {
        // Wallpaper: damask-like diamond motif + vertical stripes + stain
        vec2 p = vUV;
        float diamond = abs(fract(p.x * 0.5) - 0.5) + abs(fract(p.y * 0.5) - 0.5);
        float motif = smoothstep(0.20, 0.04, diamond);
        float stripe = 0.5 + 0.5 * sin(p.x * 22.0);
        float stain = fbm(p * 0.7);
        base = vec3(0.67, 0.59, 0.35) * (0.76 + 0.09 * stripe + 0.18 * motif + 0.14 * stain);
        // Lower wall wainscot, slightly darker
        float wainscot = 1.0 - smoothstep(0.85, 1.05, vWorldPos.y);
        base = mix(base, base * vec3(0.66, 0.64, 0.58), wainscot * 0.75);
    }
    else if (vType < 2.5)
    {
        // Drop ceiling grid, 2m cells
        vec2 g = abs(fract(vUV * 0.5) - 0.5);
        float line = 1.0 - smoothstep(0.44, 0.5, max(g.x, g.y));
        base = vec3(0.63, 0.57, 0.37) * (0.70 + 0.30 * line);
    }
    else if (vType < 5.5)
    {
        // Anomaly silhouette: abstract dark shape, no model/texture/audio
        // Dynamic silhouette: CPU controls lifetime/fade via uAnomalyAlpha.
        float presence = uAnomalyAlpha;
        // When the player walks closer, it quietly sinks into the dark.
        float camDist = length(vWorldPos - uCameraPos);
        float proximity = smoothstep(4.0, 9.0, camDist);
        presence *= proximity;
        if (presence < 0.02) discard;
        base = mix(vec3(0.52, 0.46, 0.28), vec3(0.015, 0.012, 0.010), presence * presence);
        emit = 0.0;
    }
    else
    {
        // Fluorescent panel: local lag/outage, never a full-screen flash
        float seed = hash11(floor(vWorldPos.x * 0.2 + vWorldPos.z * 0.13));
        float outage = outageFactor(seed);
        float flicker = (0.95 + 0.05 * sin(uTime * 12.0 + vWorldPos.x * 0.7))
                        * (1.0 - 0.85 * outage);
        base = vec3(1.0, 0.97, 0.86) * max(flicker, 0.15);
        emit = 1.0;
    }

    // Point lights with distance attenuation and gentle flicker
    vec3 lighting = vec3(0.22);
    for (int i = 0; i < 9; i++)
    {
        if (i >= uLightCount) break;
        vec3 toLight = uLightPos[i] - vWorldPos;
        float d = length(toLight);
        float seed = hash11(float(i) + 0.37);
        float outage = outageFactor(seed);
        float flick = (0.94 + 0.06 * sin(uTime * 9.0 + float(i) * 2.3))
                      * (1.0 - 0.85 * outage);
        float atten = 1.0 / (1.0 + 0.11 * d + 0.028 * d * d);
        lighting += vec3(1.0, 0.93, 0.74) * atten * 0.5 * flick;
    }
    lighting = min(lighting, vec3(1.12));

    vec3 color = base * lighting + base * emit * 1.3;

    // Dark exponential fog: distance actually eats visibility
    float dist = length(vWorldPos - uCameraPos);
    float fog = 1.0 - exp(-pow(dist * 0.065, 2.0));
    vec3 fogColor = FOG_COLOR;
    color = mix(color, fogColor, clamp(fog, 0.0, 0.96));

    // Vignette for uneasy atmosphere
    vec2 q = gl_FragCoord.xy / uResolution - 0.5;
    float vig = 1.0 - dot(q, q) * 1.1;
    color *= clamp(vig, 0.0, 1.0);

    FragColor = vec4(color, 1.0);
}
