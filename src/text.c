

// Vertex structure
typedef struct {
    float x, y;
    float s, t;
    float r, g, b;
} Vertex;

// Glyph data structure
typedef struct {
    char charCode;
    int x, y;
    int w, h;
    int advance;
    float s0, t0;
    float s1, t1;
} GlyphData;

// Text structure
typedef struct {
    FT_Library ftLibrary;
    FT_Face ftFace;
    
    int ascender;
    int descender;
    
    int ATLAS_WIDTH;
    int ATLAS_HEIGHT;
    GLuint atlasTexture;
    
    GlyphData *glyphs;
    int glyphsCount;
    int glyphCount;
    
    unsigned char ascii_low;
    unsigned char ascii_high;
    
    int lineHeight;
    
    GLuint vao;
    GLuint vbo;
    GLuint ibo;
    
    GLuint shaderProgram;
    
    vec2 position;
    vec2 scale;
    float rotation;
    vec4 bounds;
    bool clipText;
    
    bool showBounds;
    GLuint boundingBoxVAO;
    GLuint boundingBoxVBO;
    vec3 boundingBoxColor;
    
    bool enableWordWrap;
} Text;

Text* Text_Create(float startX, float startY, const char *fontPath, int size) {
    Text *text = (Text*)malloc(sizeof(Text));
    if (!text) {
        fprintf(stderr, "Failed to allocate memory for Text\n");
        return NULL;
    }
    
    memset(text, 0, sizeof(Text));
    
    text->position.x = startX;
    text->position.y = startY;
    text->scale.x = 1.0f;
    text->scale.y = 1.0f;
    text->rotation = 0.0f;
    text->bounds.x = 0.0f;
    text->bounds.y = 0.0f;
    text->bounds.z = 300.0f;
    text->bounds.w = 300.0f;
    text->clipText = true;
    text->showBounds = false;
    text->boundingBoxColor.x = 1.0f;
    text->boundingBoxColor.y = 0.0f;
    text->boundingBoxColor.z = 0.0f;
    text->enableWordWrap = true;
    text->ascii_low = 32;
    text->ascii_high = 126;
    
    if (FT_Init_FreeType(&text->ftLibrary)) {
        fprintf(stderr, "Failed to initialize FreeType\n");
        free(text);
        return NULL;
    }
    
    // Subpixel rendering settings
    FT_UInt interpVer = TT_INTERPRETER_VERSION_40;
    FT_Property_Set(text->ftLibrary, "truetype", "interpreter-version", &interpVer);
    FT_Library_SetLcdFilter(text->ftLibrary, FT_LCD_FILTER_DEFAULT);
    
    if (FT_New_Face(text->ftLibrary, fontPath, 0, &text->ftFace)) {
        fprintf(stderr, "Failed to load font: %s\n", fontPath);
        FT_Done_FreeType(text->ftLibrary);
        free(text);
        return NULL;
    }
    
    FT_Set_Pixel_Sizes(text->ftFace, 0, size);
    
    text->ascender = text->ftFace->size->metrics.ascender >> 6;
    text->descender = text->ftFace->size->metrics.descender >> 6;
    
    printf("Font metrics: ascender=%d, descender=%d\n", text->ascender, text->descender);
    
    Text_InitShaders(text);
    Text_InitBoundingBox(text);
    
    return text;
}

Text* Text_CreateDefault(const char *fontPath, int size) {
    return Text_Create(0.0f, 0.0f, fontPath, size);
}

void Text_Destroy(Text *text) {
    if (!text) return;
    
    if (text->glyphs) {
        free(text->glyphs);
    }
    
    if (text->vao) glDeleteVertexArrays(1, &text->vao);
    if (text->vbo) glDeleteBuffers(1, &text->vbo);
    if (text->ibo) glDeleteBuffers(1, &text->ibo);
    if (text->boundingBoxVAO) glDeleteVertexArrays(1, &text->boundingBoxVAO);
    if (text->boundingBoxVBO) glDeleteBuffers(1, &text->boundingBoxVBO);
    if (text->atlasTexture) glDeleteTextures(1, &text->atlasTexture);
    if (text->shaderProgram) glDeleteProgram(text->shaderProgram);
    
    if (text->ftFace) FT_Done_Face(text->ftFace);
    if (text->ftLibrary) FT_Done_FreeType(text->ftLibrary);
    
    free(text);
}

void Text_InitShaders(Text *text) {
    char *vertexShaderSource = readShaderSource("..\\shaders\\vs.glsl");
    char *fragmentShaderSource = readShaderSource("..\\shaders\\fs.glsl");
    
    text->shaderProgram = createShaderProgram(vertexShaderSource, fragmentShaderSource);
    
    free(vertexShaderSource);
    free(fragmentShaderSource);
}

void Text_UpdateShaders(Text *text) {
    glDeleteProgram(text->shaderProgram);
    Text_InitShaders(text);
}

void Text_InitBoundingBox(Text *text) {
    float vertices[] = {
        0.0f, 0.0f,
        1.0f, 0.0f,
        1.0f, 1.0f,
        0.0f, 1.0f,
        0.0f, 0.0f
    };
    
    glGenVertexArrays(1, &text->boundingBoxVAO);
    glGenBuffers(1, &text->boundingBoxVBO);
    
    glBindVertexArray(text->boundingBoxVAO);
    
    glBindBuffer(GL_ARRAY_BUFFER, text->boundingBoxVBO);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);
    
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), (void*)0);
    glEnableVertexAttribArray(0);
    
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindVertexArray(0);
}

int Text_NextPowerOfTwo(int n) {
    int power = 1;
    while (power < n) {
        power *= 2;
    }
    return power;
}

void Text_CreateASCIIAtlas(Text *text) {
    int maxWidth = 0;
    int maxHeight = 0;
    int padding = 1;
    
    for (unsigned char c = text->ascii_low; c < text->ascii_high; c++) {
        if (FT_Load_Char(text->ftFace, c, FT_LOAD_RENDER)) {
            continue;
        }
        if ((int)text->ftFace->glyph->bitmap.width > maxWidth) {
            maxWidth = text->ftFace->glyph->bitmap.width;
        }
        if ((int)text->ftFace->glyph->bitmap.rows > maxHeight) {
            maxHeight = text->ftFace->glyph->bitmap.rows;
        }
    }
    
    int maxGlyphWidth = maxWidth + padding * 2;
    int maxGlyphHeight = maxHeight + padding * 2;
    
    text->lineHeight = maxGlyphHeight;
    
    int numChars = text->ascii_high - text->ascii_low;
    
    int numCols = (int)ceil(sqrt(numChars));
    int numRows = (int)ceil(numChars / (float)numCols);
    
    text->ATLAS_WIDTH = maxGlyphWidth * numCols;
    text->ATLAS_HEIGHT = maxGlyphHeight * numRows;
    
    glGenTextures(1, &text->atlasTexture);
    glBindTexture(GL_TEXTURE_2D, text->atlasTexture);
    
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, text->ATLAS_WIDTH, text->ATLAS_HEIGHT,
                 0, GL_RGB, GL_UNSIGNED_BYTE, NULL);
    
    printf("Atlas dimensions: %dx%d\n", text->ATLAS_WIDTH, text->ATLAS_HEIGHT);
    printf("Glyphs: %d rows, %d columns\n", numRows, numCols);
    
    text->glyphsCount = numChars;
    text->glyphs = (GlyphData*)malloc(sizeof(GlyphData) * numChars);
    memset(text->glyphs, 0, sizeof(GlyphData) * numChars);
    
    int x = 0;
    int y = 0;
    
    for (int i = 0; i < numChars; ++i) {
        char currentChar = text->ascii_low + i;
        
        FT_UInt glyphIndex = FT_Get_Char_Index(text->ftFace, currentChar);
        
        FT_Load_Glyph(text->ftFace, glyphIndex, FT_LOAD_TARGET_LCD);
        FT_Render_Glyph(text->ftFace->glyph, FT_RENDER_MODE_LCD);
        
        int glyphWidth = (text->ftFace->glyph->bitmap.width / 3);
        int glyphHeight = text->ftFace->glyph->bitmap.rows;
        
        if (currentChar == ' ') {
            x += (text->ftFace->glyph->advance.x >> 6) + padding * 2;
            continue;
        }
        
        if (x + glyphWidth + padding * 2 > text->ATLAS_WIDTH) {
            x = 0;
            y += maxGlyphHeight + padding * 2;
            
            if (y > text->ATLAS_HEIGHT) {
                fprintf(stderr, "Error: Atlas height exceeded. Increase ATLAS_HEIGHT.\n");
                return;
            }
        }
        
        text->glyphs[i].charCode = currentChar;
        text->glyphs[i].x = text->ftFace->glyph->bitmap_left;
        text->glyphs[i].y = text->ftFace->glyph->bitmap_top;
        text->glyphs[i].w = glyphWidth;
        text->glyphs[i].h = glyphHeight;
        text->glyphs[i].advance = text->ftFace->glyph->advance.x >> 6;
        
        text->glyphs[i].s0 = (float)x / (float)text->ATLAS_WIDTH;
        text->glyphs[i].t0 = (float)y / (float)text->ATLAS_HEIGHT;
        text->glyphs[i].s1 = (float)(x + glyphWidth) / (float)text->ATLAS_WIDTH;
        text->glyphs[i].t1 = (float)(y + glyphHeight) / (float)text->ATLAS_HEIGHT;
        
        glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, glyphWidth, glyphHeight,
                       GL_RGB, GL_UNSIGNED_BYTE, text->ftFace->glyph->bitmap.buffer);
        
        x += glyphWidth + padding * 2;
    }
    
    printf("ASCII Atlas created successfully with %d glyphs\n", numChars);
}

const GlyphData* Text_FindGlyph(Text *text, char c) {
    int index = c - 32;
    if (index >= 0 && index < text->glyphsCount) {
        return &text->glyphs[index];
    }
    return NULL;
}

float Text_GetWordWidth(Text *text, const char *word, int wordLen) {
    float wordWidth = 0.0f;
    for (int i = 0; i < wordLen; i++) {
        char c = word[i];
        if (c == ' ') {
            wordWidth += (text->ftFace->glyph->advance.x >> 6);
            continue;
        }
        
        const GlyphData *glyph = Text_FindGlyph(text, c);
        if (glyph) {
            wordWidth += glyph->advance;
        }
    }
    return wordWidth;
}

void Text_WrapText(Text *text, const char *input, char **output) {
    if (!input || strlen(input) == 0) {
        *output = strdup("");
        return;
    }
    
    float availableWidth = text->bounds.z;
    
    // Count words
    int wordCount = 0;
    int inWord = 0;
    for (int i = 0; input[i]; i++) {
        if (input[i] == ' ' || input[i] == '\n') {
            if (inWord) {
                wordCount++;
                inWord = 0;
            }
            wordCount++;
        } else {
            inWord = 1;
        }
    }
    if (inWord) wordCount++;
    
    // Allocate word array
    char **words = (char**)malloc(sizeof(char*) * wordCount);
    int *wordLengths = (int*)malloc(sizeof(int) * wordCount);
    int wordIndex = 0;
    
    // Extract words
    int start = 0;
    int inCurrentWord = 0;
    for (int i = 0; i <= strlen(input); i++) {
        if (i == strlen(input) || input[i] == ' ' || input[i] == '\n') {
            if (inCurrentWord) {
                int len = i - start;
                words[wordIndex] = (char*)malloc(len + 1);
                memcpy(words[wordIndex], input + start, len);
                words[wordIndex][len] = '\0';
                wordLengths[wordIndex] = len;
                wordIndex++;
                inCurrentWord = 0;
            }
            
            if (i < strlen(input)) {
                words[wordIndex] = (char*)malloc(2);
                words[wordIndex][0] = input[i];
                words[wordIndex][1] = '\0';
                wordLengths[wordIndex] = 1;
                wordIndex++;
            }
            start = i + 1;
        } else if (!inCurrentWord) {
            start = i;
            inCurrentWord = 1;
        }
    }
    
    // Wrap text
    size_t bufferSize = strlen(input) * 2;
    char *wrappedText = (char*)malloc(bufferSize);
    wrappedText[0] = '\0';
    
    char *currentLine = (char*)malloc(bufferSize);
    currentLine[0] = '\0';
    float lineWidth = 0.0f;
    
    for (int i = 0; i < wordIndex; i++) {
        if (strcmp(words[i], "\n") == 0) {
            strcat(wrappedText, currentLine);
            strcat(wrappedText, "\n");
            currentLine[0] = '\0';
            lineWidth = 0.0f;
            continue;
        }
        
        float wordWidth = Text_GetWordWidth(text, words[i], wordLengths[i]);
        
        if (lineWidth + wordWidth <= availableWidth || strlen(currentLine) == 0) {
            strcat(currentLine, words[i]);
            lineWidth += wordWidth;
        } else {
            strcat(wrappedText, currentLine);
            strcat(wrappedText, "\n");
            strcpy(currentLine, words[i]);
            lineWidth = wordWidth;
        }
    }
    
    if (strlen(currentLine) > 0) {
        strcat(wrappedText, currentLine);
    }
    
    *output = wrappedText;
    
    // Cleanup
    for (int i = 0; i < wordIndex; i++) {
        free(words[i]);
    }
    free(words);
    free(wordLengths);
    free(currentLine);
}

void Text_RenderText(Text *text, char *textStr) {
    if (!textStr || strlen(textStr) == 0) {
        return;
    }
    
    char *processedText = textStr;
    char *wrappedText = NULL;
    
    if (text->enableWordWrap && text->clipText && text->bounds.z > 0) {
        Text_WrapText(text, textStr, &wrappedText);
        processedText = wrappedText;
    }
    
    Text_RenderTextInternal(text, processedText);
    
    if (wrappedText) {
        free(wrappedText);
    }
}

void Text_RenderTextInternal(Text *text, char *textStr) {
    if (!textStr || strlen(textStr) == 0) {
        return;
    }
    
    glBindTexture(GL_TEXTURE_2D, text->atlasTexture);
    
    glBlendFuncSeparate(GL_SRC1_COLOR, GL_ONE_MINUS_SRC1_COLOR,
                        GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    
    float currentX = 0;
    float currentY = 0;
    
    // Count renderable glyphs
    text->glyphCount = 0;
    for (int i = 0; textStr[i]; i++) {
        if (textStr[i] != '\n' && textStr[i] != ' ') {
            text->glyphCount++;
        }
    }
    
    if (text->glyphCount == 0) {
        return;
    }
    
    Vertex *vertices = (Vertex*)malloc(sizeof(Vertex) * 4 * text->glyphCount);
    GLuint *indices = (GLuint*)malloc(sizeof(GLuint) * 6 * text->glyphCount);
    
    int charIndex = 0;
    
    for (int i = 0; textStr[i]; i++) {
        char c = textStr[i];
        
        if (c == '\n') {
            currentX = 0;
            currentY += text->lineHeight;
            continue;
        }
        
        int glyphIndex = c - 32;
        int numChars = text->ascii_high - text->ascii_low;
        
        if (glyphIndex < 0 || glyphIndex >= numChars) {
            continue;
        }
        
        if (c == ' ') {
            currentX += (text->ftFace->glyph->advance.x >> 6);
            continue;
        }
        
        vec3 charColor;
        if (isdigit(c)) {
            charColor.x = 0.741f;
            charColor.y = 0.576f;
            charColor.z = 0.976f;
        } else {
            charColor.x = 0.31f;
            charColor.y = 0.706f;
            charColor.z = 0.965f;
        }
        
        float x0 = currentX + text->glyphs[glyphIndex].x;
        float y0 = currentY + text->ascender - text->glyphs[glyphIndex].y - text->descender;
        float x1 = x0 + text->glyphs[glyphIndex].w;
        float y1 = y0 + text->glyphs[glyphIndex].h;
        
        if (text->clipText) {
            float boundsLeft = text->position.x;
            float boundsTop = text->position.y;
            float boundsRight = text->position.x + text->bounds.z;
            float boundsBottom = text->position.y + text->bounds.w;
            
            if (x0 > boundsRight || y0 > boundsBottom) {
                currentX += text->glyphs[glyphIndex].advance;
                continue;
            }
        }
        
        // Top-left
        vertices[4 * charIndex + 0].x = x0;
        vertices[4 * charIndex + 0].y = y0;
        vertices[4 * charIndex + 0].s = text->glyphs[glyphIndex].s0;
        vertices[4 * charIndex + 0].t = text->glyphs[glyphIndex].t0;
        vertices[4 * charIndex + 0].r = charColor.x;
        vertices[4 * charIndex + 0].g = charColor.y;
        vertices[4 * charIndex + 0].b = charColor.z;
        
        // Bottom-left
        vertices[4 * charIndex + 1].x = x0;
        vertices[4 * charIndex + 1].y = y1;
        vertices[4 * charIndex + 1].s = text->glyphs[glyphIndex].s0;
        vertices[4 * charIndex + 1].t = text->glyphs[glyphIndex].t1;
        vertices[4 * charIndex + 1].r = charColor.x;
        vertices[4 * charIndex + 1].g = charColor.y;
        vertices[4 * charIndex + 1].b = charColor.z;
        
        // Bottom-right
        vertices[4 * charIndex + 2].x = x1;
        vertices[4 * charIndex + 2].y = y1;
        vertices[4 * charIndex + 2].s = text->glyphs[glyphIndex].s1;
        vertices[4 * charIndex + 2].t = text->glyphs[glyphIndex].t1;
        vertices[4 * charIndex + 2].r = charColor.x;
        vertices[4 * charIndex + 2].g = charColor.y;
        vertices[4 * charIndex + 2].b = charColor.z;
        
        // Top-right
        vertices[4 * charIndex + 3].x = x1;
        vertices[4 * charIndex + 3].y = y0;
        vertices[4 * charIndex + 3].s = text->glyphs[glyphIndex].s1;
        vertices[4 * charIndex + 3].t = text->glyphs[glyphIndex].t0;
                    vertices[4*charIndex + 3].r = charColor.r;
            vertices[4*charIndex + 3].g = charColor.g;
            vertices[4*charIndex + 3].b = charColor.b;
                        indices[6*charIndex + 0] = 4*charIndex + 0; // Top-left
            indices[6*charIndex + 1] = 4*charIndex + 1; // Bottom-left
            indices[6*charIndex + 2] = 4*charIndex + 3; // Top-right
            indices[6*charIndex + 3] = 4*charIndex + 3; // Top-right
            indices[6*charIndex + 4] = 4*charIndex + 1; // Bottom-left
            indices[6*charIndex + 5] = 4*charIndex + 2; // Bottom-right
            
            currentX += glyphs[glyphIndex].advance;
            charIndex++;
                    }
        
        if (charIndex == 0)
        {
            return;
        } 

        glGenVertexArrays(1, &vao);
        glGenBuffers(1, &vbo);
        glGenBuffers(1, &ibo);

        glBindVertexArray(vao);
        
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        glBufferData(GL_ARRAY_BUFFER, vertices.size() * sizeof(Vertex), 
                     vertices.data(), GL_STATIC_DRAW);
        
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, indices.size() * sizeof(GLuint),
                     indices.data(), GL_STATIC_DRAW);
        
        // Vertex position
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex),
                             (void*)0);
        glEnableVertexAttribArray(0);
        
        // Texture coordinates
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), 
                             (void*)(2 * sizeof(float)));
        glEnableVertexAttribArray(1);

        // Color
        glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), 
                             (void*)(4 * sizeof(float)));
        glEnableVertexAttribArray(2);
    }

        void draw()
    {
        if(gc.reload){
            updateShaders();
            gc.reload = false;
        }

        glUseProgram(shaderProgram);
        
        glm::mat4 projection = glm::ortho(0.0f, (float)gc.width, (float)gc.height,
                                          0.0f, -1.0f, 1.0f);

        glm::mat4 model = glm::mat4(1.0f);
        model = glm::translate(model, glm::vec3(position.x, position.y, 0.0f));
        model = glm::translate(model, glm::vec3(bounds.z * 0.5f, bounds.w * 0.5f, 0.0f));
        model = glm::rotate(model, rotation, glm::vec3(0.0f, 0.0f, 1.0f));
        model = glm::translate(model, glm::vec3(-bounds.z * 0.5f, -bounds.w * 0.5f, 0.0f));
        model = glm::scale(model, glm::vec3(scale.x, scale.y, 1.0f));
        glm::mat4 mvp = projection * model;

        setMat4(shaderProgram, "uProjection", mvp);
        
        setVec3(shaderProgram, "uTextColor", glm::vec3(ui->fontcol[0], ui->fontcol[1], ui->fontcol[2]));

        float currentTime = glfwGetTime(); 
        setFloat(shaderProgram, "uTime", currentTime);
        
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, atlasTexture);

        setInt(shaderProgram, "uAtlasTexture", 0);

        if (clipText) 
        {
            glEnable(GL_SCISSOR_TEST);
            
            int scissorX      = bounds.x;
            int scissorY      = gc.height - (bounds.w); // OpenGL has bottom-left origin
            int scissorWidth  = bounds.z;
            int scissorHeight = bounds.w;
            
            glScissor(scissorX, scissorY, scissorWidth, scissorHeight);
        }
        
        glBlendFuncSeparate(GL_SRC1_COLOR, GL_ONE_MINUS_SRC1_COLOR, 
                            GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        
        glBindVertexArray(vao);
        
        glDrawElements(GL_TRIANGLES, 6 * glyphCount, GL_UNSIGNED_INT, 0);

        if (clipText) {
            glDisable(GL_SCISSOR_TEST);
        }

        if (showBounds) 
        {
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);  

            GLuint lineShader = getLineShader(); 
            glUseProgram(lineShader);
            
            glm::mat4 boxModel = glm::mat4(1.0f);
            boxModel = glm::translate(boxModel, glm::vec3(bounds.x, bounds.y, 0.0f));
            
            boxModel = glm::translate(boxModel, glm::vec3(bounds.z * 0.5f, bounds.w * 0.5f, 0.0f));
            boxModel = glm::rotate(boxModel, rotation, glm::vec3(0.0f, 0.0f, 1.0f));
            boxModel = glm::translate(boxModel, glm::vec3(-bounds.z * 0.5f, -bounds.w * 0.5f, 0.0f));
            
            boxModel = glm::scale(boxModel, glm::vec3(bounds.z, bounds.w, 1.0f));
            
            glm::mat4 boxMVP = projection * boxModel;
            
            setMat4(lineShader, "uMVP", boxMVP);
            
            setVec3(lineShader, "uColor", boundingBoxColor);
            
            glBindVertexArray(boundingBoxVAO);
            glLineWidth(2.0f); 
            
            glDrawArrays(GL_LINE_STRIP, 0, 5); // 5 vertices to close the box
            
            glLineWidth(1.0f); // Reset line width
            glBlendFuncSeparate(GL_SRC1_COLOR, GL_ONE_MINUS_SRC1_COLOR, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA); 
        }
    }