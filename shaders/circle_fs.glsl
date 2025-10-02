#version 330 core
out vec4 FragColor;

in vec2 fragPos;

uniform vec3 color;
uniform float radius;
uniform vec2 position;
uniform vec2 resolution; 

float circle(vec2 pos, vec2 center, float rad, float blur)
{
    float d = length(pos - center);
    float c = smoothstep(rad, rad - blur, d);
    return c;
}

void main() 
{   
    vec2 uv = fragPos;
    uv.x *= resolution.x / resolution.y;  
    
    vec2 center = position;
    center.x *= resolution.x / resolution.y;  
    
    float c = circle(uv, center, radius, 0.005);
    FragColor = vec4(color, c);
}