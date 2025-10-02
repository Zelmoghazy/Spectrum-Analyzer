#version 330 core

layout (location = 0) in vec2 aPos;
layout (location = 1) in vec3 aColor;

out vec3 vertexColor;
out vec2 screenPos;
out vec2 normalizedPos;

uniform mat4 uProjection;
uniform vec2 uResolution;
uniform float uTime;

void main()
{
    gl_Position = uProjection * vec4(aPos, 0.0, 1.0);
    vertexColor = aColor;
    screenPos = (aPos + 1.0) * 0.5 * uResolution;
    normalizedPos = aPos;
}