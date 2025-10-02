#ifndef SHADERS_H
#define SHADERS_H

#include <GL/glew.h>
#include <GL/gl.h>

#include "util.h"

char* readShaderSource(const char* filepath);
GLuint compileShader(GLenum type, const char* source);
GLuint createShaderProgram(const char* vertexSource, const char* fragmentSource);
void setBool(unsigned int ID, const char* name, int value);
void setInt(unsigned int ID, const char* name, int value);
void setFloat(unsigned int ID, const char* name, float value);
void setFloat2(unsigned int ID, const char* name, float value1, float value2);
void setVec3(unsigned int ID, const char* name, vec3f_t *vector);
void setMat4(unsigned int ID, const char* name, mat4x4_t *matrix);

#endif // SHADERS_H