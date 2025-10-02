#version 330 core

in vec3 vertexColor;
out vec4 FragColor;

uniform float uTime;
uniform vec2 uResolution;
uniform float uAmplitude;
uniform int uBarCount;

void main()
{
    vec3 color = vertexColor;
    color *= (0.8 + uAmplitude * 0.5);
    float pulse = 0.05 * sin(uTime * 4.0);
    color += vec3(pulse * uAmplitude);
    color = clamp(color, 0.0, 1.0);
    FragColor = vec4(color, 1.0);
}
