#include <GLES/gl.h>
#include <stdio.h>

int main(void) {
    GLuint vbo = 0;
    const GLfloat vertices[] = {
        0.0f, 0.5f, 0.0f,
       -0.5f,-0.5f, 0.0f,
        0.5f,-0.5f, 0.0f
    };

    printf("vendor:   %s\n", glGetString(GL_VENDOR));
    printf("renderer: %s\n", glGetString(GL_RENDERER));
    printf("version:  %s\n", glGetString(GL_VERSION));

    glGenBuffers(1, &vbo);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);
    glEnableClientState(GL_VERTEX_ARRAY);
    glVertexPointer(3, GL_FLOAT, 0, (const void *)0);
    glDrawArrays(GL_TRIANGLES, 0, 3);

    GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
        fprintf(stderr, "gl error: 0x%x\n", err);
        return 1;
    }
    glDeleteBuffers(1, &vbo);
    return 0;
}
