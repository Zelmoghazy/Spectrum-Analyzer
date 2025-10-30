#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "shaders.h"

char* readShaderSource(const char* filepath) 
{
    FILE* file = fopen(filepath, "rb");
    if (!file) {
        printf("ERROR::SHADER::FILE_NOT_SUCCESFULLY_READ\n");
        return NULL;
    }
    
    // Get file size
    fseek(file, 0, SEEK_END);
    long file_size = ftell(file);
    fseek(file, 0, SEEK_SET);
    
    // Allocate buffer and read file
    char* buffer = (char*)malloc(file_size + 1);
    if (!buffer) {
        fclose(file);
        return NULL;
    }
    
    size_t bytes_read = fread(buffer, 1, file_size, file);
    buffer[bytes_read] = '\0';
    
    fclose(file);
    return buffer;
}

GLuint compileShader(GLenum type, const char* source) 
{
    GLuint shader = glCreateShader(type);

    // attach shader source code to the shader object
    glShaderSource(shader, 1, &source, NULL);
    // compile the shader
    glCompileShader(shader);

    // Check for compilation errors
    int success;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &success);
    if (!success) {
        char infoLog[512];
        glGetShaderInfoLog(shader, 512, NULL, infoLog);
        fprintf(stderr, "Shader compilation error:\n%s\n", infoLog);
    }

    return shader;
}

// Create a shader program from vertex and fragment shaders
GLuint createShaderProgram(const char* vertexSource, const char* fragmentSource) 
{
    GLuint vertexShader = compileShader(GL_VERTEX_SHADER, vertexSource);
    GLuint fragmentShader = compileShader(GL_FRAGMENT_SHADER, fragmentSource);

    // Link both shaders into a shader program
    GLuint shaderProgram = glCreateProgram();
    glAttachShader(shaderProgram, vertexShader);
    glAttachShader(shaderProgram, fragmentShader);
    glLinkProgram(shaderProgram);

    // Check for linking errors
    int success;
    glGetProgramiv(shaderProgram, GL_LINK_STATUS, &success);
    if (!success) {
        char infoLog[512];
        glGetProgramInfoLog(shaderProgram, 512, NULL, infoLog);
        fprintf(stderr, "Shader program linking error:\n%s\n", infoLog);
    }

    glDeleteShader(vertexShader);
    glDeleteShader(fragmentShader);

    return shaderProgram;
}

void setBool(unsigned int ID, const char* name, int value) 
{         
    glUniform1i(glGetUniformLocation(ID, name), value); 
}

void setInt(unsigned int ID, const char* name, int value) 
{ 
    glUniform1i(glGetUniformLocation(ID, name), value); 
}

void setFloat(unsigned int ID, const char* name, float value)
{ 
    glUniform1f(glGetUniformLocation(ID, name), value); 
}

void setFloat2(unsigned int ID, const char* name, float value1, float value2)
{ 
    glUniform2f(glGetUniformLocation(ID, name), value1, value2); 
}

void setVec3(unsigned int ID, const char* name, vec3f_t *vector) 
{
    unsigned int loc = glGetUniformLocation(ID, name);
    glUniform3fv(loc, 1, vector);
}

void setMat4(unsigned int ID, const char* name, mat4x4_t *matrix) 
{
    unsigned int loc = glGetUniformLocation(ID, name);
    /* my matrix implementation is row major and I wont change it !! */
    glUniformMatrix4fv(loc, 1, GL_TRUE, matrix);
}
