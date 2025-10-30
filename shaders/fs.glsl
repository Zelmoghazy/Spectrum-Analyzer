#version 330 core

in vec3 vertexColor;
in vec2 screenPos;
in vec2 normalizedPos;

out vec4 FragColor;

uniform float uTime;

void main()
{
    vec3 color = vertexColor;
    FragColor = vec4(color, 1.0);
}