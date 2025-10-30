#include "GL/glew.h"
#include "GLFW/glfw3.h"
#include "include/util.h"

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "./external/include/stb_image.h"
#include "./external/include/stb_image_write.h"
#include "./external/include/stb_truetype.h"

#include "./external/include/fft.h"
#include "./external/include/kiss_fft.h"
#include "./external/include/mpg123.h"

#define MINIAUDIO_IMPLEMENTATION
#include "./external/include/miniaudio.h"

#define DR_WAV_IMPLEMENTATION
#include "./external/include/dr_wav.h"

#define PROF_IMPLEMENTATION
#include "./include/util.h"
#include "./include/font.h"
#include "./include/prof.h"
#include "./include/arena.h"
#include "./include/shaders.h"
#include "./include/base_graphics.h"

#define WINDOW_WIDTH        1024
#define WINDOW_HEIGHT       720

#define FRAME_HISTORY_SIZE  64

#define FFT_ORDER           11
#define FFT_SIZE            (1<<FFT_ORDER)
#define SPECTRUM_BANDS_MAX  1024   // <= FFT_SIZE/2
#define BUFFER_SIZE         4096

#define MAX_GRID_VERTICES   2000


// #define KISS_FFT            1


typedef enum {
    AUDIO_MODE_MP3,
    AUDIO_MODE_WAV,
    AUDIO_MODE_DEBUG,
    AUDIO_MODE_COUNT
} audio_mode_t;

typedef enum {
    WAVE_SINE,
    WAVE_SQUARE,
    WAVE_SAW,
    WAVE_TRIANGLE
} audio_debug_waveform_t;

typedef struct 
{
    mpg123_handle *mh;
    drwav         wav;
    
    ma_device audio_device;
    ma_device_config device_config;

    f32 *audio_buffer;
    f32 *fft_input;

    f32 *spectrum;
    f32 *spectrum_smoothed;
    
    #ifdef KISS_FFT
        kiss_fft_cpx *fft_output;  
        kiss_fft_cfg fft_cfg;      
    #else 
        WDL_FFT_COMPLEX *fft_output;
    #endif    
    
    
    f32 *playback_buffer;
    i32 playback_buffer_size;
    volatile i32 playback_read_pos;
    volatile i32 playback_write_pos;
    
    i32 sample_rate;
    i32 channels;
    i64 total_samples;
    i64 current_sample;
    i32 buffer_pos;
    
    i32 is_playing;
    i32 is_done;
    i32 audio_device_started;
    
    f64 audio_start_time;      // When audio started playing (wall clock time)
    f64 pause_offset;          // Accumulated pause time
    f64 last_pause_time;       // When we last paused
    i32 samples_per_update;    // How many samples to process per frame
    f64 target_sample_time;    // Target time for current sample position

    audio_mode_t mode;

    /* Debug stuff */
    f32 audio_dbg_freq;
    f32 audio_dbg_phase;
    audio_debug_waveform_t waveform;
} audio_data_t;

typedef struct 
{
    i32 viz_mode;           

    f32 sensitivity;
    f32 decay_rate;
    f32 color_hue;
    f32 glow_intensity;   
    f32 color_speed;      
    i32 num_bars;           
    f32 bar_spacing;      
    
    i32 show_peaks;
    i32 color_cycle;
    i32 logarithmic;    
    i32 filled_spectrum;

    f32 slope_compensation;
    f32 slope_center_freq;
    i32 window_type;
} viz_params_t;

typedef struct 
{
    f32 x, y;     
    f32 r, g, b;  
} vertex_t;

typedef struct 
{
    GLuint vao;
    GLuint vbo;
    GLuint shader_program;
    i32 vertex_count;
} render_obj_t;

typedef struct
{
    render_obj_t obj;
    f32 rad;
    f32 x;
    f32 y;
    vec3f_t color;
}circle_t;

enum button_id
{
    NOT_ASSIGNED,
    PAUSE_BUTTON,
    RESTART_BUTTON,
    BUTTON_COUNT
};

typedef struct 
{
    enum button_id id;
    f32 x;
    f32 y;
    f32 w;
    f32 h;
    vec3f_t color;
    render_obj_t obj;
    i32 is_hovered;
    i32 is_touched;
}button_t;

struct context_t
{
    void               *window;
    u32                 screen_width;
    u32                 screen_height;

    audio_data_t        g_audio;
    viz_params_t        g_viz;

    u32                 mouseX;
    u32                 mouseLastX;
    u32                 mouseY;
    u32                 mouseLastY;
    bool                firstMouse;
    bool                left_button_down;
    bool                right_button_down;

    GLFWcursor          *hand_cursor;
    GLFWcursor          *regular_cursor;

    /* FLAGS */
    bool                running;
    bool                resize;
    bool                rescale;
    bool                render;
    bool                dock;
    bool                capture;
    bool                profile;
    bool                changed;

    /* TIME */
    u32                 start_time;
    u64                 last_render_time;
    f64                 dt;
    u64                 render_interval;
    #ifdef _WIN32
        LARGE_INTEGER   last_frame_start;
    #else
        struct timespec last_frame_start;
    #endif
    f64                 frame_history[FRAME_HISTORY_SIZE];
    i32                 frame_idx;
    f64                 average_frame_time;
    f64                 current_fps;

    arena_t             *frame_arena;
}gc;

char frametime[BUFFER_SIZE];

char prof_buf[64][BUFFER_SIZE];
i32 prof_buf_count;
i32 prof_max_width;

render_obj_t spectrum_bars;
render_obj_t spectrum_lines;
render_obj_t waveform;
render_obj_t circular_spectrum;
render_obj_t progress_bar;
render_obj_t grid_lines;

circle_t circle_test;

button_t buttons[64];
i32 buttons_count;

void render_all(void);
void init_shaders(void);
f64 get_audio_playback_time();
void flush_audio_buffers(void);
int allocate_audio_buffers(void);
void *create_window(u32 width, u32 height, const char *title);
int init_audio(const char *filename);
void free_mp3_decoder();

void audio_data_callback(ma_device* pDevice, void* pOutput, const void* pInput, ma_uint32 frameCount)
{
    (void)pInput; 

    audio_data_t* audio = (audio_data_t*)pDevice->pUserData;
    f32* output = (f32*)pOutput;
    
    if (!audio->is_playing) 
    {
        memset(output, 0, frameCount * audio->channels * sizeof(f32));
        return;
    }
    
    i32 samples_available;
    if (audio->playback_write_pos >= audio->playback_read_pos) 
    {
        samples_available = audio->playback_write_pos - audio->playback_read_pos;
    } 
    else 
    {
        samples_available = audio->playback_buffer_size - audio->playback_read_pos + audio->playback_write_pos;
    }
    
    // convert samples to frames
    /*
        A sample is a value or a set of values (multichannel signal) of a signal at a given time instant.
        A frame is a vector or a matrix (multichannel signal) of buffered samples of consecutive times stacked together. 
     */
    u32 frames_available = samples_available / audio->channels;

    // if available frames is less than what they asked what can we do ?? fill the rest with silence !!
    u32 frames_to_copy = MIN(frameCount, frames_available);
    
    for (u32 frame = 0; frame < frames_to_copy; frame++) 
    {
        for (i32 ch = 0; ch < audio->channels; ch++) 
        {
            output[frame * audio->channels + ch] = audio->playback_buffer[audio->playback_read_pos];
            audio->playback_read_pos = INC_WRAP(audio->playback_read_pos, audio->playback_buffer_size);
        }
    }
    
    // Fill remaining frames with silence if we don't have enough data
    if (frames_to_copy < frameCount) 
    {
        i32 remaining_samples = (frameCount - frames_to_copy) * audio->channels;
        memset(&output[frames_to_copy * audio->channels], 0, remaining_samples * sizeof(f32));
    }
}

void framebuffer_size_callback(GLFWwindow* window, int width, int height)
{
    (void)window;
    gc.screen_width  = width;
    gc.screen_height = height;

    glViewport(0, 0, gc.screen_width, gc.screen_height);
}

void error_callback(int error, const char* description) 
{
    fprintf(stderr, "GLFW Error %d: %s\n", error, description);
}

void window_refresh_callback(GLFWwindow* window)
{
    glfwSwapBuffers(window);
}

void window_pos_callback(GLFWwindow* window, int xpos, int ypos) 
{
    printf("Window moved to position: (%d, %d)\n",xpos, ypos);
}

void get_mouse_delta(f32 *xoffset, f32 *yoffset)
{
    if (gc.firstMouse)
    {
        gc.mouseLastX = gc.mouseX;
        gc.mouseLastY = gc.mouseY;
        gc.firstMouse = false;
    }

    *xoffset = (f32)gc.mouseX - (f32)gc.mouseLastX;
    *yoffset = (f32)gc.mouseLastY - (f32)gc.mouseY; // reversed since y-coordinates range from bottom to top

    gc.mouseLastX = gc.mouseX;
    gc.mouseLastY = gc.mouseY;
}

void mouse_callback(GLFWwindow* window, f64 xpos, f64 ypos)
{
    (void)window;

    gc.mouseX = (u32)xpos;
    gc.mouseY = (u32)ypos;

    f32 xoffset, yoffset;
    get_mouse_delta(&xoffset, &yoffset);
}

void scroll_callback(GLFWwindow* window, double xoffset, double yoffset) 
{
    (void)window;
    (void)xoffset;
    (void)yoffset;

    f32 scroll_sensitivity = 20.0f;
    f32 scaled_x = (f32)xoffset * scroll_sensitivity;
    f32 scaled_y = (f32)yoffset * scroll_sensitivity;
    (void)scaled_x;
    (void)scaled_y;
}

void mouse_button_callback(GLFWwindow* window, int button, int action, int mods)
{
    (void)window;
    (void)mods;
    
    if (button == GLFW_MOUSE_BUTTON_LEFT)
    {
        gc.left_button_down = (action == GLFW_PRESS);
    }
    else if (button == GLFW_MOUSE_BUTTON_RIGHT)
    {
        gc.right_button_down = (action == GLFW_PRESS);
    }

    if(gc.right_button_down)
    {
        printf("Right Click\n");
    }
    if(gc.left_button_down)
    {
        printf("Left Click\n");
    }
}

void drop_callback(GLFWwindow* window, int count, const char** paths) 
{
    for (int i = 0; i < count; i++){
        printf("Dropped file: %s\n", paths[i]);
    }
}

void toggle_audio()
{
    f64 current_time = glfwGetTime();
    
    if (gc.g_audio.is_playing) 
    {
        // Pausing
        ma_device_stop(&gc.g_audio.audio_device);
        gc.g_audio.is_playing = 0;
        gc.g_audio.audio_device_started = 0;
        gc.g_audio.last_pause_time = current_time;
        printf("Audio paused at %.2f seconds\n", get_audio_playback_time());
    } 
    else 
    {
        // Resuming
        if(!gc.g_audio.is_done)
        {
            if (!gc.g_audio.audio_device_started) 
            {
                if (ma_device_start(&gc.g_audio.audio_device) == MA_SUCCESS) 
                {
                    gc.g_audio.audio_device_started = 1;
                    gc.g_audio.is_playing = 1;
    
                    printf("Audio device started\n");
                } 
                else 
                {
                    fprintf(stderr, "Failed to start audio device\n");
                    return;
                }
            }
            if (gc.g_audio.audio_start_time == 0.0) 
            {
                // First time playing
                gc.g_audio.audio_start_time = current_time;
            } 
            else
            {
                // Resuming from pause
                gc.g_audio.pause_offset += current_time - gc.g_audio.last_pause_time;
            }
            gc.g_audio.is_playing = 1;
            printf("Audio resumed at %.2f seconds\n", get_audio_playback_time());
        }
    }
}

void restart_audio()
{
    if (gc.g_audio.audio_device_started) {
        ma_device_stop(&gc.g_audio.audio_device);
    }

    switch(gc.g_audio.mode)
    {
        case AUDIO_MODE_MP3:
            mpg123_seek(gc.g_audio.mh, 0, SEEK_SET);
            break;
        case AUDIO_MODE_WAV:
            drwav_seek_to_pcm_frame(&gc.g_audio.wav, 0);
            break;
        case AUDIO_MODE_DEBUG:
        case AUDIO_MODE_COUNT:
            break;
    }

    gc.g_audio.is_done = 0;
    gc.g_audio.current_sample = 0;
    gc.g_audio.pause_offset = 0.0;
    gc.g_audio.last_pause_time = 0.0;
    
    flush_audio_buffers();
    
    if (gc.g_audio.is_playing) {
        // If playing, restart the timer from now
        ma_device_start(&gc.g_audio.audio_device);
        gc.g_audio.audio_device_started = 1;
        gc.g_audio.audio_start_time = glfwGetTime();
    } else {
        // If paused, reset to indicate "not started yet"
        gc.g_audio.audio_start_time = 0.0;
        gc.g_audio.audio_device_started = 0;
        gc.g_audio.is_playing = 0;
    }
    printf("Restarted at 0.00 seconds\n");
}

void key_callback(GLFWwindow* window, int key, int scancode, int action, int mods) 
{
    (void)window;
    (void)scancode;
    (void)mods;

    if (action == GLFW_PRESS || action == GLFW_REPEAT) 
    {
        switch (key) {
            case GLFW_KEY_SPACE:
                toggle_audio();
                break;
            case GLFW_KEY_R:
                restart_audio();
                break;
            case GLFW_KEY_1: 
            case GLFW_KEY_2: 
            case GLFW_KEY_3: 
            case GLFW_KEY_4:
                gc.g_viz.viz_mode = key - GLFW_KEY_1;
                printf("Visualization mode: %d\n", gc.g_viz.viz_mode);
                if(gc.g_viz.viz_mode == 3){
                    gc.g_viz.num_bars = 64;
                }
                break;
            case GLFW_KEY_UP:
                gc.g_viz.sensitivity = fminf(gc.g_viz.sensitivity + 0.1f, 5.0f);
                printf("Sensitivity: %.1f\n", gc.g_viz.sensitivity);
                break;
            case GLFW_KEY_DOWN:
                gc.g_viz.sensitivity = fmaxf(gc.g_viz.sensitivity - 0.1f, 0.1f);
                printf("Sensitivity: %.1f\n", gc.g_viz.sensitivity);
                break;
            case GLFW_KEY_P:
                gc.g_viz.show_peaks = !gc.g_viz.show_peaks;
                printf("Peaks: %s\n", gc.g_viz.show_peaks ? "on" : "off");
                break;
            case GLFW_KEY_EQUAL: // + key
                if (gc.g_viz.num_bars < 512) {
                    gc.g_viz.num_bars *= 2;
                    printf("Bars: %d\n", gc.g_viz.num_bars);
                }
                break;
            case GLFW_KEY_MINUS:
                if (gc.g_viz.num_bars > 8) {
                    gc.g_viz.num_bars /= 2;
                    printf("Bars: %d\n", gc.g_viz.num_bars);
                }
                break;
            case GLFW_KEY_LEFT_BRACKET: // [
                gc.g_viz.bar_spacing = fmaxf(gc.g_viz.bar_spacing - 0.05f, 0.0f);
                printf("Bar spacing: %.2f\n", gc.g_viz.bar_spacing);
                break;
            case GLFW_KEY_RIGHT_BRACKET: // ]
                gc.g_viz.bar_spacing = fminf(gc.g_viz.bar_spacing + 0.05f, 0.5f);
                printf("Bar spacing: %.2f\n", gc.g_viz.bar_spacing);
                break;
            case GLFW_KEY_G:
                gc.g_viz.glow_intensity += 0.1f;
                if (gc.g_viz.glow_intensity > 2.0f) gc.g_viz.glow_intensity = 0.0f;
                printf("Glow intensity: %.1f\n", gc.g_viz.glow_intensity);
                break;
            case GLFW_KEY_C:
                gc.g_viz.color_speed += 0.2f;
                if (gc.g_viz.color_speed > 3.0f) gc.g_viz.color_speed = 0.0f;
                printf("Color speed: %.1f\n", gc.g_viz.color_speed);
                break;
            case GLFW_KEY_L:
                gc.g_viz.logarithmic = !gc.g_viz.logarithmic;
                printf("Logarithmic scaling: %s\n", gc.g_viz.logarithmic ? "on" : "off");
                break;
            case GLFW_KEY_D:
            if(gc.g_audio.mode == AUDIO_MODE_MP3)
            {
                gc.g_audio.mode = AUDIO_MODE_DEBUG;
            }else{
                gc.g_audio.mode = AUDIO_MODE_MP3;
            }
            break;
            case GLFW_KEY_S:
                if (mods & GLFW_MOD_SHIFT) {
                    gc.g_viz.slope_compensation = fmaxf(gc.g_viz.slope_compensation - 0.5f, 0.0f);
                } else {
                    gc.g_viz.slope_compensation = fminf(gc.g_viz.slope_compensation + 0.5f, 12.0f);
                }
                printf("Slope compensation: %.1f dB/octave\n", gc.g_viz.slope_compensation);
                break;
                
            // NEW: Window type cycling
            case GLFW_KEY_W:
                gc.g_viz.window_type = (gc.g_viz.window_type + 1) % 4;
                printf("Window: %s\n", 
                    gc.g_viz.window_type == 0 ? "Rectangular" :
                    gc.g_viz.window_type == 1 ? "Hamming" :
                    gc.g_viz.window_type == 2 ? "Blackman-Harris" : "Blackman");
                break;
            case GLFW_KEY_F11:
                glfwMaximizeWindow(gc.window);
            break;
            case GLFW_KEY_ESCAPE:
                glfwSetWindowShouldClose(window, GLFW_TRUE);
                break;
        }
    }
}

void char_callback(GLFWwindow* window, unsigned int codepoint) 
{
    (void)window;

    if (codepoint >= 32 && codepoint <= 126) {

    }
}

void prof_record_results(void)
{
    for (int i = 0; i < g_prof_storage.count; i++) 
    {
        if (g_prof_storage.entries[i].hit_count > 0) 
        {
            snprintf(prof_buf[i], BUFFER_SIZE, "[PROFILE] %s[%llu]: %.6f ms (total)", 
                   g_prof_storage.entries[i].label,
                   (unsigned long long)g_prof_storage.entries[i].hit_count,
                   g_prof_storage.entries[i].elapsed_ms);

            i32 text_length = (i32)strlen(prof_buf[i]);
            if(text_length > prof_max_width){
                prof_max_width = text_length;
            }
            
            prof_buf_count++;
        }
    }
}

void poll_events(void)
{
    glfwPollEvents();
}

void init_fft_cfg()
{
    #ifdef KISS_FFT
        gc.g_audio.fft_cfg = kiss_fft_alloc(FFT_SIZE, 0, NULL, NULL);
        if (!gc.g_audio.fft_cfg) {
            fprintf(stderr, "kiss_fft_alloc failed\n");
            return -1;
        }
        gc.g_audio.fft_output = malloc(FFT_SIZE * sizeof(kiss_fft_cpx));
    #else
        WDL_fft_init();
        gc.g_audio.fft_output = malloc(FFT_SIZE * sizeof(WDL_FFT_COMPLEX));
    #endif
}

int init_wav_decoder(const char *filename)
{
    if (!drwav_init_file(&gc.g_audio.wav, filename, NULL)) 
    {
        fprintf(stderr, "drwav failed to open the file.\n");
        return -1;
    }
    gc.g_audio.sample_rate = gc.g_audio.wav.sampleRate;
    gc.g_audio.channels = gc.g_audio.wav.channels;
    gc.g_audio.total_samples = gc.g_audio.wav.totalPCMFrameCount;
    gc.g_audio.current_sample = 0;
    gc.g_audio.buffer_pos = 0;
    return 0;
}

int init_mp3_decoder(const char *filename)
{
    int err;

    if ((err = mpg123_init()) != MPG123_OK) {
        fprintf(stderr, "mpg123_init failed: %s\n", mpg123_plain_strerror(err));
        return -1;
    }

    gc.g_audio.mh = mpg123_new(NULL, &err);

    if (!gc.g_audio.mh) {
        fprintf(stderr, "mpg123_new failed: %s\n", mpg123_plain_strerror(err));
        return -1;
    }

    
    if ((err = mpg123_open(gc.g_audio.mh, filename)) != MPG123_OK) {
        fprintf(stderr, "mpg123_open failed: %s\n", mpg123_plain_strerror(err));
        return -1;
    }
    
    long rate;
    int channels, encoding;
    if ((err = mpg123_getformat(gc.g_audio.mh, &rate, &channels, &encoding)) != MPG123_OK) {
        fprintf(stderr, "mpg123_getformat failed: %s\n", mpg123_plain_strerror(err));
        return -1;
    }
    
    if (encoding != MPG123_ENC_SIGNED_16) {
        fprintf(stderr, "Unexpected audio format: %d (expected %d)\n", encoding, MPG123_ENC_SIGNED_16);
        return -1;
    }
    
    mpg123_format_none(gc.g_audio.mh);
    // Ensure that it wont change
    mpg123_format(gc.g_audio.mh, rate, MPG123_MONO | MPG123_STEREO, MPG123_ENC_SIGNED_16);

    gc.g_audio.sample_rate = rate;
    gc.g_audio.channels = channels;
    gc.g_audio.total_samples = mpg123_length(gc.g_audio.mh);
    gc.g_audio.current_sample = 0;
    gc.g_audio.buffer_pos = 0;

    return 0;
}

void free_mp3_decoder()
{
    if (gc.g_audio.mh) {
        mpg123_close(gc.g_audio.mh);
        mpg123_delete(gc.g_audio.mh);
        mpg123_exit();
    }
}

void free_wav_decoder()
{
    drwav_uninit(&gc.g_audio.wav);
}

i32 init_audio_device()
{
    gc.g_audio.device_config = ma_device_config_init(ma_device_type_playback);
    gc.g_audio.device_config.playback.format = ma_format_f32;
    gc.g_audio.device_config.playback.channels = gc.g_audio.channels;
    gc.g_audio.device_config.sampleRate = gc.g_audio.sample_rate;
    gc.g_audio.device_config.dataCallback = audio_data_callback;
    gc.g_audio.device_config.pUserData = &gc.g_audio;

    if (ma_device_init(NULL, &gc.g_audio.device_config, &gc.g_audio.audio_device) != MA_SUCCESS) {
        fprintf(stderr, "Failed to initialize audio device\n");
        return -1;
    }

    return 0;
}

int init_audio(const char *filename)
{
    gc.g_audio.mode = AUDIO_MODE_MP3;
    gc.g_audio.waveform = WAVE_SINE;
    gc.g_audio.is_playing = 0;
    gc.g_audio.is_done = 0;
    gc.g_audio.audio_device_started = 0;
    
    const char* ext = get_file_extension(filename);
    if(!ext){
        fprintf(stderr,"Couldn't parse the file extension.");
        return -1;
    }

    if(!strncmp(ext,"mp3",strlen(ext)))
    {
        init_mp3_decoder(filename);
        gc.g_audio.mode = AUDIO_MODE_MP3;
    }
    else if(!strncmp(ext,"wav",strlen(ext)))
    {
        init_wav_decoder(filename);
        gc.g_audio.mode = AUDIO_MODE_WAV;
    }
    else
    {
        fprintf(stderr,"No decoder available for the %s file format.",ext);
        return -1;
    }

    init_fft_cfg();

    allocate_audio_buffers();
        
    /* Debug */
    gc.g_audio.audio_dbg_freq = 20.0f;
    animation_start((u64)&gc.g_audio.audio_dbg_freq, 20.0f, 0.0f, 18000.0f, 0.0f, 10.0f, EASE_IN_OUT_CUBIC);

    init_audio_device();
    
    printf("Loaded: %s\n", filename);
    printf("Sample rate: %d Hz, Channels: %d\n", gc.g_audio.sample_rate, gc.g_audio.channels);
    printf("Duration: %.2f seconds\n", (f32)gc.g_audio.total_samples / gc.g_audio.sample_rate);

    return 0;
}

void cleanup_audio() 
{
    if (gc.g_audio.audio_device_started) {
        ma_device_stop(&gc.g_audio.audio_device);
    }
    ma_device_uninit(&gc.g_audio.audio_device);

    #ifdef KISS_FFT
        if (gc.g_audio.fft_cfg) {
            kiss_fft_free(gc.g_audio.fft_cfg);
            gc.g_audio.fft_cfg = NULL;
        }
    #endif
    
    free_mp3_decoder();
    
    // Free allocated memory
    if (gc.g_audio.audio_buffer) 
        free(gc.g_audio.audio_buffer);
    if (gc.g_audio.fft_input) 
        free(gc.g_audio.fft_input);
    if (gc.g_audio.fft_output) 
        free(gc.g_audio.fft_output);
    if (gc.g_audio.spectrum) 
        free(gc.g_audio.spectrum);
    if (gc.g_audio.spectrum_smoothed) 
        free(gc.g_audio.spectrum_smoothed);
     if (gc.g_audio.playback_buffer) 
        free(gc.g_audio.playback_buffer);
}

void init_render_object(render_obj_t* obj, i32 max_vertices, char* vs, char* fs) 
{
    char* vertexShaderSource   = readShaderSource(vs); 
    char* fragmentShaderSource = readShaderSource(fs); 

    obj->shader_program = createShaderProgram(vertexShaderSource, fragmentShaderSource);
    
    glGenVertexArrays(1, &obj->vao);
    glGenBuffers(1, &obj->vbo);
    
    glBindVertexArray(obj->vao);
    glBindBuffer(GL_ARRAY_BUFFER, obj->vbo);
    
    glBufferData(GL_ARRAY_BUFFER, max_vertices * sizeof(vertex_t), NULL, GL_DYNAMIC_DRAW);
    
    // Position attribute
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(vertex_t), (void*)offsetof(vertex_t, x));
    glEnableVertexAttribArray(0);
    
    // Color attribute
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(vertex_t), (void*)offsetof(vertex_t, r));
    glEnableVertexAttribArray(1);
    
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindVertexArray(0);
    
    obj->vertex_count = 0;
}

render_obj_t init_circle(char* vs, char* fs)
{
    f32 vertices[] = 
    {
        -1.0f, -1.0f,
         1.0f, -1.0f,
         1.0f,  1.0f,

        -1.0f, -1.0f,
         1.0f,  1.0f,
        -1.0f,  1.0f
    };

    char* vertexShaderSource   = readShaderSource(vs); 
    char* fragmentShaderSource = readShaderSource(fs); 

    render_obj_t circle;
    
    circle.vertex_count = sizeof(vertices) / (2 * sizeof(f32)); 
    circle.shader_program = createShaderProgram(vertexShaderSource, fragmentShaderSource);
    
    glGenVertexArrays(1, &circle.vao);
    glGenBuffers(1, &circle.vbo);
    
    glBindVertexArray(circle.vao);
    
    glBindBuffer(GL_ARRAY_BUFFER, circle.vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);
    
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(f32), (void*)0);
    glEnableVertexAttribArray(0);
    
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindVertexArray(0);

    return circle;
}

render_obj_t init_rect(char* vs, char* fs)
{
    f32 vertices[] = 
    {
        -0.5f, -0.5f,
         0.5f, -0.5f,
         0.5f,  0.5f,

        -0.5f, -0.5f,
         0.5f,  0.5f,
        -0.5f,  0.5f
    };

    char* vertexShaderSource   = readShaderSource(vs); 
    char* fragmentShaderSource = readShaderSource(fs); 

    render_obj_t rect;
    
    rect.vertex_count = sizeof(vertices) / (2 * sizeof(f32)); // 6 vertices
    rect.shader_program = createShaderProgram(vertexShaderSource, fragmentShaderSource);
    
    glGenVertexArrays(1, &rect.vao);
    glGenBuffers(1, &rect.vbo);
    
    glBindVertexArray(rect.vao);
    
    glBindBuffer(GL_ARRAY_BUFFER, rect.vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);
    
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(f32), (void*)0);
    glEnableVertexAttribArray(0);
    
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindVertexArray(0);

    return rect;
}

void init_viz_params(void) 
{
    gc.g_viz = (viz_params_t)
    {
        .viz_mode = 0,
        .sensitivity = 1.0f,
        .decay_rate = 0.95f,
        .color_hue = 0.2f,
        .show_peaks = 0,
        .num_bars = SPECTRUM_BANDS_MAX,         
        .bar_spacing = 0.0f,    
        .glow_intensity = 0.2f,
        .color_speed = 0.5f,
        .logarithmic = 1 ,
        .color_cycle = 0 ,

        .slope_compensation = 4.5f,
        .slope_center_freq = 1000.0f,
        .window_type = 2
    };
}

void init_grid() 
{
    init_render_object(&grid_lines, 2000,  // Enough vertices for grid lines
                      "..\\shaders\\vs.glsl", "..\\shaders\\fs.glsl");
}

void init_buttons()
{
    buttons[0].color = (vec3f_t){0.306f, 0.98f, 0.482f};
    buttons[0].obj = init_rect("..\\shaders\\quad_vs.glsl", "..\\shaders\\quad_fs.glsl");
    buttons[0].x = 0.0f;
    buttons[0].y = 0.0f;
    buttons[0].w = 0.9f;
    buttons[0].h = 0.5f;
}

void init_time()
{
    gc.render_interval  = 20;
    gc.last_render_time = 0;
    
    get_time(&gc.last_frame_start);
    
    for (int i = 0; i < FRAME_HISTORY_SIZE; i++) {
        gc.frame_history[i] = 1.0 / 60.0; 
    }
    gc.frame_idx = 0;
    gc.current_fps = 60.0;
}

void monitors_info()
{
    int monitor_count;
    GLFWmonitor** monitors = glfwGetMonitors(&monitor_count);
    for (int i = 0; i < monitor_count; i++) {
        const GLFWvidmode* mode = glfwGetVideoMode(monitors[i]);
        printf("Monitor %d: %dx%d @%dHz\n", i, mode->width, mode->height, mode->refreshRate);
    }
}

void set_clipboard(char *txt)
{
    glfwSetClipboardString(gc.window, txt);
}

char *get_clipboard()
{
    return glfwGetClipboardString(gc.window);
}

void custom_cursor(char *path)
{
    int cursor_width, cursor_height;
    unsigned char* cursor_pixels = stbi_load(path, &cursor_width, &cursor_height, NULL, 4);
    GLFWimage cursor_image = {cursor_width, cursor_height, cursor_pixels};
    GLFWcursor* custom_cursor = glfwCreateCursor(&cursor_image, 0, 0);
    glfwSetCursor(gc.window, custom_cursor);
    stbi_image_free(cursor_pixels);
}

void set_window_icon(char *path)
{
    // Load and set window icon
    GLFWimage icon;
    icon.pixels = stbi_load(path, &icon.width, &icon.height, NULL, 4);
    if (icon.pixels) {
        glfwSetWindowIcon(gc.window, 1, &icon);
        stbi_image_free(icon.pixels);
    } else {
        fprintf(stderr, "Failed to load window icon\n");
    }
}

void set_dark_mode(GLFWwindow *window)
{
    #ifdef _WIN32
        HWND hwnd = glfwGetWin32Window(window);
        if (!hwnd){
            return;
        }
        BOOL value = TRUE;
        DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &value, sizeof(value));
        SetWindowTheme(hwnd, L"DarkMode_Explorer", NULL);
        SetWindowPos(hwnd, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
    #endif
}

void *create_window(u32 width, u32 height, const char *title)
{
    if (!glfwInit()) {
        fprintf(stderr, "Failed to initialize GLFW\n");
        return NULL;
    }

    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_RESIZABLE, GL_TRUE);
    glfwWindowHint(GLFW_SAMPLES, 8); // Enable multisampling for smoother edges
    
    GLFWwindow *window = CHECK_PTR(glfwCreateWindow((int)width, (int)height, title, NULL, NULL));
    
    glfwMakeContextCurrent(window);
    
    glViewport(0, 0, (int)width, (int)height);
    
    glfwSetKeyCallback(window, key_callback);
    glfwSetCharCallback(window, char_callback);
    glfwSetErrorCallback(error_callback);
    glfwSetFramebufferSizeCallback(window, framebuffer_size_callback);
    glfwSetWindowRefreshCallback(window, window_refresh_callback);
    glfwSetCursorPosCallback(window, mouse_callback);
    glfwSetScrollCallback(window, scroll_callback);
    glfwSetMouseButtonCallback(window, mouse_button_callback);
    glfwSetDropCallback(window, drop_callback);
    glfwSetWindowPosCallback(window, window_pos_callback);

    glewExperimental = GL_TRUE;
    GLenum err = glewInit();
    if (err != GLEW_OK) {
        fprintf(stderr, "GLEW initialization error: %s\n", glewGetErrorString(err));
        return NULL;
    }
    
    glEnable(GL_MULTISAMPLE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    // glEnable(GL_DEPTH_TEST);

    glfwSwapInterval(1);

    monitors_info();
    
    printf("OpenGL Version: %s\n", glGetString(GL_VERSION));
    printf("GLSL Version: %s\n", glGetString(GL_SHADING_LANGUAGE_VERSION));

    gc.hand_cursor = glfwCreateStandardCursor(GLFW_HAND_CURSOR);
    gc.regular_cursor = glfwCreateStandardCursor(GLFW_ARROW_CURSOR);

    return window;
}

f64 get_audio_playback_time()
{
    if (!gc.g_audio.is_playing) {
        return (f64)gc.g_audio.current_sample / gc.g_audio.sample_rate;
    }
    
    f64 current_time = glfwGetTime();
    f64 elapsed_time = current_time - gc.g_audio.audio_start_time - gc.g_audio.pause_offset;
    return elapsed_time;
}

i64 get_target_sample_position()
{
    f64 playback_time = get_audio_playback_time();
    return (i64)(playback_time * gc.g_audio.sample_rate);
}

i32 get_next_audio_block_samples()
{
    gc.g_audio.samples_per_update = gc.g_audio.sample_rate / gc.current_fps;

    // where we should be in the audio stream based on real time
    i64 target_sample = get_target_sample_position();

    i64 sample_diff = target_sample - gc.g_audio.current_sample;

    i64 max_drift = gc.g_audio.sample_rate; // one second drift

    if (sample_diff > max_drift) 
    {
        // We're too far behind, seek forward
        mpg123_seek(gc.g_audio.mh, target_sample, SEEK_SET);
        gc.g_audio.current_sample = target_sample;
        sample_diff = 0;
    } 
    else if (sample_diff < -max_drift) 
    {
        // We're too far ahead, seek back
        mpg123_seek(gc.g_audio.mh, target_sample, SEEK_SET);
        gc.g_audio.current_sample = target_sample;
        sample_diff = 0;
    }

    i32 samples_to_read = gc.g_audio.samples_per_update;

    // Adjust for drift - if we're behind, read more samples but dont read too much
    // gradually fix the drift
    if (sample_diff > 0) 
    {
        samples_to_read += (i32)MIN(sample_diff, gc.g_audio.samples_per_update / 2);
    }

    return samples_to_read;
}

float frequency_compensation(int bin, int total_bins, float sample_rate) 
{
    if (bin <= 0) return 0.0f;
    
    float frequency = (float)bin * sample_rate / (2.0f * total_bins);
    
    float log_freq = log10f(frequency + 1.0f);
    float compensation = 1.0f + log_freq * 0.8f; 
    
    return compensation;
}

int allocate_audio_buffers(void)
{
    gc.g_audio.audio_buffer = malloc(BUFFER_SIZE * sizeof(f32));
    gc.g_audio.fft_input = malloc(FFT_SIZE * sizeof(f32));

    gc.g_audio.spectrum = malloc(SPECTRUM_BANDS_MAX * sizeof(f32));
    gc.g_audio.spectrum_smoothed = malloc(SPECTRUM_BANDS_MAX * sizeof(f32));

    // Allocate a buffer that can hold 2 seconds of audio
    gc.g_audio.playback_buffer_size = 2 * gc.g_audio.sample_rate * gc.g_audio.channels;
    gc.g_audio.playback_buffer = malloc(gc.g_audio.playback_buffer_size * sizeof(f32));
    gc.g_audio.playback_read_pos = 0;
    gc.g_audio.playback_write_pos = 0;

    gc.g_audio.audio_start_time = 0.0;
    gc.g_audio.pause_offset = 0.0;
    gc.g_audio.last_pause_time = 0.0;
    gc.g_audio.samples_per_update = gc.g_audio.sample_rate / gc.current_fps;

    if (!gc.g_audio.audio_buffer || !gc.g_audio.fft_input ||
        !gc.g_audio.fft_output   || !gc.g_audio.spectrum  || 
        !gc.g_audio.spectrum_smoothed || !gc.g_audio.playback_buffer) 
    {
        fprintf(stderr, "Memory allocation failed\n");
        return -1;
    }
        
    memset(gc.g_audio.audio_buffer, 0, BUFFER_SIZE * sizeof(f32));
    memset(gc.g_audio.fft_input, 0, FFT_SIZE * sizeof(f32));
    memset(gc.g_audio.spectrum, 0, SPECTRUM_BANDS_MAX * sizeof(f32));
    memset(gc.g_audio.spectrum_smoothed, 0, SPECTRUM_BANDS_MAX * sizeof(f32));
    memset(gc.g_audio.playback_buffer, 0, gc.g_audio.playback_buffer_size * sizeof(f32));

    return 0;
}

void flush_audio_buffers(void)
{
    gc.g_audio.playback_read_pos = 0;
    gc.g_audio.playback_write_pos = 0;
    memset(gc.g_audio.playback_buffer, 0, gc.g_audio.playback_buffer_size * sizeof(f32));
    
    gc.g_audio.buffer_pos = 0;
    memset(gc.g_audio.audio_buffer, 0, BUFFER_SIZE * sizeof(f32));
    
    memset(gc.g_audio.fft_input, 0, FFT_SIZE * sizeof(f32));
    memset(gc.g_audio.spectrum, 0, SPECTRUM_BANDS_MAX * sizeof(f32));
    memset(gc.g_audio.spectrum_smoothed, 0, SPECTRUM_BANDS_MAX * sizeof(f32));
}

void write_sample(f32 left, f32 right)
{
    f32 mono = Clamp((left + right) * 0.5f, -1.0f, 1.0f);

    // Store mono signal in circular buffer
    gc.g_audio.audio_buffer[gc.g_audio.buffer_pos] = mono;
    gc.g_audio.buffer_pos = INC_WRAP(gc.g_audio.buffer_pos, BUFFER_SIZE);
    
    // Playback buffer stuff
    i32 next_write_pos = INC_WRAP(gc.g_audio.playback_write_pos, gc.g_audio.playback_buffer_size);

    if (next_write_pos == gc.g_audio.playback_read_pos) 
    {
        // buffer is full
        return;
    }

    if (gc.g_audio.channels == 1) 
    {
        gc.g_audio.playback_buffer[gc.g_audio.playback_write_pos] = mono;
        gc.g_audio.playback_write_pos = next_write_pos;
    } 
    else 
    {
        // For stereo, store both channels
        gc.g_audio.playback_buffer[gc.g_audio.playback_write_pos] = left;
        gc.g_audio.playback_write_pos = INC_WRAP(gc.g_audio.playback_write_pos, gc.g_audio.playback_buffer_size);
        
        next_write_pos = INC_WRAP(gc.g_audio.playback_write_pos, gc.g_audio.playback_buffer_size);
        if (next_write_pos != gc.g_audio.playback_read_pos) 
        {
            gc.g_audio.playback_buffer[gc.g_audio.playback_write_pos] = right;
            gc.g_audio.playback_write_pos = next_write_pos;
        }
    }
}

static void fill_audio_buffers(i16 *buffer, i32 samples)
{
    for (i32 i = 0; i < samples; i++) 
    {
        i16 left = buffer[i * gc.g_audio.channels];  // index 16-bit samples
        i16 right = 0;
        // If you have a mono signal let the right channel be the same as the left
        if(gc.g_audio.channels > 1)
        {
            right = buffer[i * gc.g_audio.channels + 1];
        }
        else
        {
            right = left;
        }

        // (-32768 to 32767) to float (-1.0 to 1.0)
        f32 left_f  = (f32)left  / ((f32)max_i16 + 1.0f);
        f32 right_f = (f32)right / ((f32)max_i16 + 1.0f);

        write_sample(left_f, right_f);
    }
    gc.g_audio.current_sample += samples;
}

// smoothing function tapers the edges of a signal toward zero before applying Fourier Transform.
void apply_window_function(f32 *buffer, i32 buf_size, i32 window_type, f32 *power_correction)
{
    f32 dwindowpos = M_PI * 2.0f / buf_size;

    for (i32 i = 0; i < buf_size; i++)
    {
        f32 windowpos = i * dwindowpos;
        f32 window_value;
        
        switch(window_type)
        {
            case 1: // Hamming
                window_value = 0.53836f - cosf(windowpos) * 0.46164f;
                break;
                
            case 2: // Blackman-Harris
                window_value = 0.35875f - 0.48829f * cosf(windowpos) + 
                              0.14128f * cosf(2.0f * windowpos) - 
                              0.01168f * cosf(3.0f * windowpos);
                break;
                
            case 3: // Blackman
                window_value = 0.42f - 0.5f * cosf(windowpos) + 
                              0.08f * cosf(2.0f * windowpos);
                break;
                
            case 0: // Rectangular
            default:
                window_value = 1.0f;
                break;
        }
        
        buffer[i] *= window_value;
    }
    
    // no idea how to calculate it correctly ??
    *power_correction = 10.0f;
}

f32 calculate_slope_compensation(i32 bin, f32 sample_rate, f32 slope_db_per_octave, f32 center_freq)
{
    if (bin <= 0 || slope_db_per_octave == 0.0f)
        return 1.0f;

    f32 frequency = (f32)bin * sample_rate / (2.0f * FFT_SIZE);
    if (frequency <= 0.0f)
        return 1.0f;

    f32 octaves = logf(frequency / center_freq) / logf(2.0f);
    f32 compensation_db = slope_db_per_octave * octaves;
    return powf(10.0f, compensation_db / 20.0f);
}

void update_audio_analysis() 
{
    if (!gc.g_audio.is_playing)
    {
        // Slowly decay the spectrum when no audio is playing
        for (i32 i = 0; i < SPECTRUM_BANDS_MAX; i++) {
            gc.g_audio.spectrum_smoothed[i] *= 0.95f;
        }
        return;
    }
    
    i32 samples_to_read = get_next_audio_block_samples();
    
    // 16-bit PCM sample = 2 bytes, stereo -> 2 samples (left + right) = 4 bytes
    size_t bytes_to_read = samples_to_read * 2 * gc.g_audio.channels;
    
    switch(gc.g_audio.mode)
    {
        case AUDIO_MODE_MP3:
        {
            byte *buffer = ARENA_ALLOC(gc.frame_arena, bytes_to_read); 
            size_t done; // number of actually decoded bytes
            
            // read raw audio data from the file
            int err = mpg123_read(gc.g_audio.mh, buffer, bytes_to_read, &done);
            
            if (err == MPG123_OK || err == MPG123_NEW_FORMAT) 
            {
                // mono would be 2 bytes per sample, stereo 4 bytes
                i32 samples = done / (2 * gc.g_audio.channels); 
                fill_audio_buffers((i16*)buffer, samples);
            } 
            else if (err == MPG123_DONE) 
            {
                gc.g_audio.is_playing = 0;
                gc.g_audio.is_done = 1;
            }
            break;
        }
        case AUDIO_MODE_WAV:
        {
            byte *buffer = ARENA_ALLOC(gc.frame_arena, bytes_to_read);
            
            /*
                frame = samples / number of channels
                which is what we actually used in all the previous code
                we refer to it as Sample = (one time point across all channels)
            */ 
            drwav_uint64 samples_read = drwav_read_pcm_frames_s16(&gc.g_audio.wav, samples_to_read, (drwav_int16*)buffer);

            if (samples_read > 0) 
            {
                fill_audio_buffers((i16*)buffer, (i32)samples_read);
            } 
            else 
            {
                gc.g_audio.is_playing = 0;
                gc.g_audio.is_done = 1;
            }
            break;
        }
        case AUDIO_MODE_DEBUG:
        {
            f32 phase_increment = (2.0f * M_PI * gc.g_audio.audio_dbg_freq) / gc.g_audio.sample_rate;

            for(i32 i = 0; i < samples_to_read; i++)
            {
                f32 sample = 0.0f;
                f32 amp = 0.3f;

                switch(gc.g_audio.waveform)
                {
                    case WAVE_SINE:
                        sample = sinf(gc.g_audio.audio_dbg_phase) * 0.3f;
                        break;
                    case WAVE_SQUARE:
                        sample = (sinf(gc.g_audio.audio_dbg_phase) > 0.0f ? amp : -amp);
                        break;
                    case WAVE_SAW:
                        sample = (gc.g_audio.audio_dbg_phase / M_PI - 1.0f) * amp;
                        break;
                        
                    case WAVE_TRIANGLE:
                        sample = (2.0f * fabsf(2.0f * (gc.g_audio.audio_dbg_phase / (2.0f * M_PI) - 0.5f)) - 1.0f) * amp;
                        break;
                }

                gc.g_audio.audio_dbg_phase += phase_increment;

                if (gc.g_audio.audio_dbg_phase > 2.0f * M_PI) {
                    gc.g_audio.audio_dbg_phase = fmodf(gc.g_audio.audio_dbg_phase, 2.0f * M_PI);
                }

                write_sample(sample, sample);
            }

            gc.g_audio.current_sample += samples_to_read;

            break;
        }
    }

    // Copy latest audio data to FFT input buffer (pick the last FFT_SIZE samples)
    i32 start_pos = WRAP_INDEX(gc.g_audio.buffer_pos - FFT_SIZE , BUFFER_SIZE);
    
    if (start_pos + FFT_SIZE <= BUFFER_SIZE) 
    {
        // no wrapping just copy
        memcpy(gc.g_audio.fft_input, &gc.g_audio.audio_buffer[start_pos], FFT_SIZE * sizeof(f32));
    } 
    else 
    {
        i32 first_part = BUFFER_SIZE - start_pos;
        i32 second_part = FFT_SIZE - first_part;
        
        memcpy(gc.g_audio.fft_input, &gc.g_audio.audio_buffer[start_pos], first_part * sizeof(f32));
        memcpy(&gc.g_audio.fft_input[first_part], gc.g_audio.audio_buffer, second_part * sizeof(f32));
    }
    
    #if 0
    // Apply Hanning window
    for (i32 i = 0; i < FFT_SIZE; i++) 
    {
        f32 window = 0.5f * (1.0f - cosf(2.0f * M_PI * i / (FFT_SIZE - 1)));
        gc.g_audio.fft_input[i] *= window;
    }
    #endif

    f32 power_correction;

    apply_window_function(gc.g_audio.fft_input, FFT_SIZE, gc.g_viz.window_type, &power_correction);

    memset(gc.g_audio.spectrum, 0, SPECTRUM_BANDS_MAX * sizeof(f32));
    
    // Perform FFT
    #ifdef KISS_FFT
        memset(gc.g_audio.fft_output, 0, FFT_SIZE * sizeof(kiss_fft_cpx));
        kiss_fft_cpx *fft_input = ARENA_ALLOC(gc.frame_arena, FFT_SIZE * sizeof(kiss_fft_cpx));
        for (int i = 0; i < FFT_SIZE; i++) 
        {
            fft_input[i].r = gc.g_audio.fft_input[i];  // Real part
            fft_input[i].i = 0.0f;                     // Imaginary part
        }
        kiss_fft(gc.g_audio.fft_cfg, fft_input, gc.g_audio.fft_output);
    #else
        /* 
            Expects WDL_FFT_COMPLEX input[0..len-1] scaled by 1.0/len, returns
            WDL_FFT_COMPLEX output[0..len-1] order by WDL_fft_permute(len). 

            the order of the output is special, it is not in-order and it is not bit-reverse ordered, 
            it's the order defined by that function.and of course they are complex pairs. 
            so if you do WDL_FFT_COMPLEX arr[1024]; then set ar[0].re to the first sample, ar[0].im to 0, etc,
            and fill 1024 samples (ideally windowed), then call WDL_fft(arr,1024,0), 
            then ar[WDL_fft_permute(1024,0)] will be the DC vector (only the magnitude of that vector is significant),
            ar[WDL_fft_permute(1024,1)] will be the lowest frequency bin vector 
            (take sqrt(re*re+im*im) for the magnitude),etc, then ar[WDL_fft_permute(1024,511)] 
            will be the nyquist vector (only the magnitude of that vector will be significant).
        */

        memset(gc.g_audio.fft_output, 0, FFT_SIZE * sizeof(WDL_FFT_COMPLEX));

        // Prepare complex input for FFT
        for (int i = 0; i < FFT_SIZE; i++) 
        {
            gc.g_audio.fft_output[i].re = gc.g_audio.fft_input[i]*(1.0f/FFT_SIZE);
            gc.g_audio.fft_output[i].im = 0.0f;
        }

        WDL_fft(gc.g_audio.fft_output, FFT_SIZE, 0);

        WDL_FFT_COMPLEX *temp_output = ARENA_ALLOC(gc.frame_arena, FFT_SIZE * sizeof(WDL_FFT_COMPLEX));
        
        // Copy original data to temp buffer
        memcpy(temp_output, gc.g_audio.fft_output, FFT_SIZE * sizeof(WDL_FFT_COMPLEX));
        
        for (int i = 0; i < FFT_SIZE; i++) 
        {
            int permuted_idx = WDL_fft_permute(FFT_SIZE, i);
            gc.g_audio.fft_output[i] = temp_output[permuted_idx];
        }
    #endif

    
    f32 noise_floor_db = -90.0f; 
    f32 noise_threshold_linear = powf(10.0f, noise_floor_db / 20.0f);

    for (i32 i = 1; i < SPECTRUM_BANDS_MAX; i++) 
    {
        f32 real,imag = 0.0f;

        #ifdef KISS_FFT
            real = gc.g_audio.fft_output[i].r;
            imag = gc.g_audio.fft_output[i].i;
        #else
            real = gc.g_audio.fft_output[i].re;
            imag = gc.g_audio.fft_output[i].im;
        #endif

        f32 magnitude = sqrtf(real * real + imag * imag);
        
        #ifdef KISS_FFT
            magnitude = magnitude * 2.0f / FFT_SIZE; 
        #else
            magnitude = magnitude * 2.0f;
        #endif

        // Compensate for windowing
        magnitude *= power_correction;

        f32 slope_gain = calculate_slope_compensation(i, gc.g_audio.sample_rate, 
                                                      gc.g_viz.slope_compensation,
                                                      gc.g_viz.slope_center_freq);
        magnitude *= slope_gain;

        if (magnitude < noise_threshold_linear) {
            magnitude = noise_threshold_linear;
        }

        /*
            Decibels are a relative measurement unit it is 10 times the decimal logarithm 
            of the ratio between two values of a variable. The calculation of decibels uses a
            logarithm to allow very large or very small relations to be represented with a 
            conveniently small number.

            When expressing a power ratio, it is defined as ten times the logarithm in base 10.
            That is, a change in power by a factor of 10 corresponds to a 10 dB change in level.

            Sound Power = Area * Sound Intensity
            Sound Intensity = (Sound Pressure)^2 / (Acoustic Impedance ??)
            dB = 10log(Power/Power_ref) = 20log(Pressure/Pressure_ref)
         */
        f32 magnitude_db = 20.0f * log10f(magnitude+ 1e-6f);
        
        f32 min_db = -90.0f;
        f32 max_db = 0.0f;

        f32 normalized = Clamp(NORMALIZE(magnitude_db, min_db, max_db), 0.0f, 1.0f);

        normalized *= gc.g_viz.sensitivity;
        normalized = Clamp(normalized, 0.0f, 1.0f);
        
        gc.g_audio.spectrum[i] = normalized;
        
        f32 smoothing_factor = gc.g_viz.decay_rate;

        gc.g_audio.spectrum_smoothed[i] = LERP_F32(gc.g_audio.spectrum[i], gc.g_audio.spectrum_smoothed[i], smoothing_factor);
    }
}

void update_fps(void)
{
    gc.dt = get_time_difference(&gc.last_frame_start);
    
    gc.frame_history[gc.frame_idx] = gc.dt;
    gc.frame_idx = (gc.frame_idx + 1) % FRAME_HISTORY_SIZE;
    
    f64 totalTime = 0.0;
    for (int i = 0; i < FRAME_HISTORY_SIZE; i++) {
        totalTime += gc.frame_history[i];
    }
    gc.average_frame_time = totalTime / FRAME_HISTORY_SIZE;
    gc.current_fps = (gc.average_frame_time > 0.0) ? (1.0 / gc.average_frame_time) : 0.0;
}

void clear_background(f32 r, f32 g, f32 b, f32 a)
{
    glClearColor(r, g, b, a);
    // only clear the color buffer
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}

void present_frame() 
{
    glfwSwapBuffers((GLFWwindow*)gc.window);
}

void draw_render_object(render_obj_t *obj, vertex_t *vertices)
{
    // Upload vertex data
    glBindBuffer(GL_ARRAY_BUFFER, obj->vbo);
    glBufferSubData(GL_ARRAY_BUFFER, 0, obj->vertex_count * sizeof(vertex_t), vertices);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    // Draw
    glBindVertexArray(obj->vao);
    glDrawArrays(GL_TRIANGLES, 0, obj->vertex_count);
    glBindVertexArray(0);

    glDisable(GL_BLEND);
}

void draw_render_object_wireframe(render_obj_t *obj, vertex_t *vertices) 
{
    glBindBuffer(GL_ARRAY_BUFFER, obj->vbo);
    glBufferSubData(GL_ARRAY_BUFFER, 0, obj->vertex_count * sizeof(vertex_t), vertices);
    
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    
    // Enable line smoothing for better quality
    glEnable(GL_LINE_SMOOTH);
    glHint(GL_LINE_SMOOTH_HINT, GL_NICEST);
    
    glBindVertexArray(obj->vao);
    glDrawArrays(GL_LINES, 0, obj->vertex_count);
    glBindVertexArray(0);
    
    glDisable(GL_LINE_SMOOTH);
    glDisable(GL_BLEND);
}

void draw_render_object_line_strip(render_obj_t *obj, vertex_t *vertices, f32 line_width) 
{
    glBindBuffer(GL_ARRAY_BUFFER, obj->vbo);
    glBufferSubData(GL_ARRAY_BUFFER, 0, obj->vertex_count * sizeof(vertex_t), vertices);
    
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    
    glEnable(GL_LINE_SMOOTH);
    glHint(GL_LINE_SMOOTH_HINT, GL_NICEST);
    
    glLineWidth(line_width);

    glBindVertexArray(obj->vao);
    glDrawArrays(GL_LINE_STRIP, 0, obj->vertex_count);
    glBindVertexArray(0);
    
    glDisable(GL_LINE_SMOOTH);
    glDisable(GL_BLEND);

    glLineWidth(1.0f); // Reset line width
}

void draw_render_object_line_loop(render_obj_t *obj, vertex_t *vertices, f32 line_width) 
{
    glBindBuffer(GL_ARRAY_BUFFER, obj->vbo);
    glBufferSubData(GL_ARRAY_BUFFER, 0, obj->vertex_count * sizeof(vertex_t), vertices);
    
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    
    glEnable(GL_LINE_SMOOTH);
    glHint(GL_LINE_SMOOTH_HINT, GL_NICEST);
    
    glLineWidth(line_width);

    glBindVertexArray(obj->vao);
    glDrawArrays(GL_LINE_LOOP, 0, obj->vertex_count);
    glBindVertexArray(0);
    
    glDisable(GL_LINE_SMOOTH);
    glDisable(GL_BLEND);

    glLineWidth(1.0f); // Reset line width
}

void draw_render_object_polygon(render_obj_t *obj, vertex_t *vertices) 
{
    glBindBuffer(GL_ARRAY_BUFFER, obj->vbo);
    glBufferSubData(GL_ARRAY_BUFFER, 0, obj->vertex_count * sizeof(vertex_t), vertices);
    
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    
    // Enable polygon smoothing for anti-aliased edges (optional)
    glEnable(GL_POLYGON_SMOOTH);
    glHint(GL_POLYGON_SMOOTH_HINT, GL_NICEST);

    glBindVertexArray(obj->vao);
    glDrawArrays(GL_TRIANGLE_FAN, 0, obj->vertex_count);
    glBindVertexArray(0);
    
    glDisable(GL_POLYGON_SMOOTH);
    glDisable(GL_BLEND);
}

void render_spectrum_bars() 
{
    i32 num_bars = gc.g_viz.num_bars;
    
    vertex_t *vertices = ARENA_ALLOC(gc.frame_arena, sizeof(vertex_t) * num_bars * 12);   
    i32 vertex_count = 0;
    
    f32 total_width = 2.0f;
    f32 bar_width = (total_width / num_bars) * (1.0f - gc.g_viz.bar_spacing);
    f32 gap_width = (total_width / num_bars) * gc.g_viz.bar_spacing;
    f32 band_width = bar_width + gap_width;
    
    f32 min_freq = 20.0f;
    f32 max_freq = 20000.0f;

    f32 nyquist_freq = gc.g_audio.sample_rate / 2.0f;
    
    if (nyquist_freq < max_freq) {
        max_freq = nyquist_freq;
    }
    /*
        we have about SPECTRUM_BANDS_MAX bins to represesnt the entire spectrum
        we have to map bunch of frequencies to their corresponding bin
     */
    int max_bin = (int)((max_freq / nyquist_freq) * (SPECTRUM_BANDS_MAX - 1));
    max_bin = Clamp(max_bin, 1, SPECTRUM_BANDS_MAX - 1);
    
    i32 usable_bins = max_bin - 1;  // From bin 1 to max_bin
    
    for (i32 i = 0; i < num_bars; i++) 
    {
        f32 x_left = -1.0f + i * band_width;
        f32 x_right = x_left + bar_width;
        
        i32 bin_start, bin_end;
        
        if (gc.g_viz.logarithmic) 
        {
            f32 bar_ratio_start = (f32)i / (f32)num_bars;
            f32 bar_ratio_end = (f32)(i + 1) / (f32)num_bars;
            
            // convert to log space
            f32 log_min = log10f(min_freq);
            f32 log_max = log10f(max_freq);
            
            // freq range of this bar 
            f32 freq_start = powf(10.0f, LERP_F32(log_min, log_max, bar_ratio_start));
            f32 freq_end = powf(10.0f, LERP_F32(log_min, log_max, bar_ratio_end));
            
            // Bin index = (frequency / max_freq) * usable_bins
            bin_start = (i32)((freq_start / max_freq) * usable_bins) + 1;
            bin_end = (i32)((freq_end / max_freq) * usable_bins) + 1;
        } 
        else 
        {
            // Each bar represents an equal frequency range
            bin_start = (i32)((f32)i / (f32)num_bars * usable_bins) + 1;
            bin_end = (i32)((f32)(i + 1) / (f32)num_bars * usable_bins) + 1;
        }
        
        bin_start = Clamp(bin_start, 1, max_bin);
        bin_end = Clamp(bin_end, 1, max_bin);
        
        if (bin_end <= bin_start) {
            bin_end = bin_start + 1;
        }
        
        // Average samples in bin range
        f32 height_sum = 0.0f;
        i32 bin_count = bin_end - bin_start;
        
        for (i32 bin = bin_start; bin < bin_end; bin++) {
            height_sum += gc.g_audio.spectrum_smoothed[bin];
        }
        
        f32 height = height_sum / (f32)bin_count;
        
        height *= 2.0f;
        
        f32 y_bottom = -1.0f;
        f32 y_top = y_bottom + height;
        
        f32 screen_position_ratio = (float)i / (float)(num_bars - 1);
        f32 base_hue = gc.g_viz.color_hue + screen_position_ratio * 0.5f;
        f32 final_hue = fmodf(base_hue, 1.0f);

        f32 saturation = LERP_F32(0.3f, 1.0f, height);
        f32 value = LERP_F32(0.2f, 1.0f, height) + gc.g_viz.glow_intensity * 0.1f;
        
        f32 r, g, b;
        hsv_to_rgb(fmodf(final_hue, 1.0f), saturation, value, &r, &g, &b);
        
        // Create triangles
        vertices[vertex_count++] = (vertex_t){x_left,y_bottom,r,g,b};
        vertices[vertex_count++] = (vertex_t){x_right,y_bottom,r,g,b};
        vertices[vertex_count++] = (vertex_t){x_right,y_top,r,g,b};
        
        vertices[vertex_count++] = (vertex_t){x_left,y_bottom,r,g,b};
        vertices[vertex_count++] = (vertex_t){x_right,y_top,r,g,b};
        vertices[vertex_count++] = (vertex_t){x_left,y_top,r,g,b};
        
        // Peak indicators
        if (gc.g_viz.show_peaks && height > 0.1f) 
        {
            f32 peak_height = 0.03f;
            f32 peak_y_bottom = y_top + 0.01f;
            f32 peak_y_top = peak_y_bottom + peak_height;
            
            f32 peak_r = 0.9f + r * 0.1f;
            f32 peak_g = 0.9f + g * 0.1f;
            f32 peak_b = 0.9f + b * 0.1f;
            
            vertices[vertex_count++] = (vertex_t){x_left,peak_y_bottom,peak_r,peak_g,peak_b};
            vertices[vertex_count++] = (vertex_t){x_right,peak_y_bottom,peak_r,peak_g,peak_b};
            vertices[vertex_count++] = (vertex_t){x_right,peak_y_top,peak_r,peak_g,peak_b};
            
            vertices[vertex_count++] = (vertex_t){x_left,peak_y_bottom,peak_r,peak_g,peak_b};
            vertices[vertex_count++] = (vertex_t){x_right,peak_y_top,peak_r,peak_g,peak_b};
            vertices[vertex_count++] = (vertex_t){x_left,peak_y_top,peak_r,peak_g,peak_b};
        }
    }
    
    spectrum_bars.vertex_count = vertex_count;
    draw_render_object(&spectrum_bars, vertices);
}

#if 0
void render_spectrum_lines() 
{
    i32 num_bars = gc.g_viz.num_bars;

    vertex_t *vertices = ARENA_ALLOC(gc.frame_arena, sizeof(vertex_t) * num_bars);   
    i32 vertex_count = 0;

    f32 total_width = 2.0f;   
    f32 point_spacing = total_width / (num_bars - 1);

    float nyquist_freq = gc.g_audio.sample_rate / 2.0f;
    float max_freq = 20000.0f;
    
    if (nyquist_freq < max_freq) {
        max_freq = nyquist_freq;
    }
    
    int max_bin = (int)((max_freq / nyquist_freq) * (SPECTRUM_BANDS_MAX - 1));
    max_bin = Clamp(max_bin, 1, SPECTRUM_BANDS_MAX - 1);
    
    i32 usable_bins = max_bin - 1;  // From bin 1 to max_bin

    for (i32 i = 0; i < num_bars; i++) 
    {
        f32 x_pos = -1.0f + i * point_spacing;

        f32 frequency_ratio = (f32)i / (f32)(num_bars-1);
        i32 bin_start, bin_end;


        if (gc.g_viz.logarithmic) 
        {
            float min_freq = 20.0f;
            
            float bar_ratio_start = (float)i / (float)num_bars;
            float bar_ratio_end = (float)(i + 1) / (float)num_bars;
            
            float log_min = log10f(min_freq);
            float log_max = log10f(max_freq);
            
            float freq_start = powf(10.0f, log_min + bar_ratio_start * (log_max - log_min));
            float freq_end = powf(10.0f, log_min + bar_ratio_end * (log_max - log_min));
            
            bin_start = (int)((freq_start / max_freq) * usable_bins) + 1;
            bin_end = (int)((freq_end / max_freq) * usable_bins) + 1;
        } 
        else 
        {
            bin_start = (int)((float)i / (float)num_bars * usable_bins) + 1;
            bin_end = (int)((float)(i + 1) / (float)num_bars * usable_bins) + 1;
        }

        bin_start = Clamp(bin_start, 1, max_bin);
        bin_end = Clamp(bin_end, 1, max_bin);
        
        if (bin_end <= bin_start) {
            bin_end = bin_start + 1;
        }
        
        f32 height_sum = 0.0f;
        i32 bin_count = bin_end - bin_start;
        
        for (i32 bin = bin_start; bin < bin_end; bin++) {
            height_sum += gc.g_audio.spectrum_smoothed[bin];
        }
        
        f32 height = height_sum / (f32)bin_count;

        f32 amplitude_db = 20.0f * log10f(height + 1e-6f);
        f32 min_db = -60.0f;
        f32 max_db = 0.0f;
        
        f32 normalized_amplitude = (amplitude_db - min_db) / (max_db - min_db);
        normalized_amplitude = Clamp(normalized_amplitude, 0.0f, 1.0f);
        
        height = powf(normalized_amplitude, 0.5f) * 2.0f;  // Scale to fill screen

        f32 y_pos = -1.0f + height; // Start from bottom and go up

        f32 base_hue = gc.g_viz.color_hue + frequency_ratio * 0.3f;
        f32 hue_shift = sinf(glfwGetTime() * gc.g_viz.color_speed + frequency_ratio * 6.28f) * 0.1f;
        f32 final_hue = base_hue + hue_shift;

        f32 saturation = 0.8f + height * 0.2f;
        f32 value = 0.4f + height * 0.6f + gc.g_viz.glow_intensity * 0.2f;

        f32 r, g, b;
        hsv_to_rgb(fmodf(final_hue, 1.0f), saturation, value, &r, &g, &b);

        vertices[vertex_count++] = (vertex_t){x_pos, y_pos, r, g, b};
    }

    spectrum_lines.vertex_count = vertex_count;

    draw_render_object_line_strip(&spectrum_lines,vertices,2.0f);
}
#endif

void catmull_rom_point(f32 t, vertex_t p0, vertex_t p1, vertex_t p2, vertex_t p3, vertex_t *out)
{
    f32 t2 = t * t;
    f32 t3 = t2 * t;
    
    // Catmull-Rom basis matrix coefficients
    f32 c0 = -0.5f * t3 + t2 - 0.5f * t;
    f32 c1 = 1.5f * t3 - 2.5f * t2 + 1.0f;
    f32 c2 = -1.5f * t3 + 2.0f * t2 + 0.5f * t;
    f32 c3 = 0.5f * t3 - 0.5f * t2;
    
    out->x = c0 * p0.x + c1 * p1.x + c2 * p2.x + c3 * p3.x;
    out->y = c0 * p0.y + c1 * p1.y + c2 * p2.y + c3 * p3.y;
    out->r = c0 * p0.r + c1 * p1.r + c2 * p2.r + c3 * p3.r;
    out->g = c0 * p0.g + c1 * p1.g + c2 * p2.g + c3 * p3.g;
    out->b = c0 * p0.b + c1 * p1.b + c2 * p2.b + c3 * p3.b;
}

void render_spectrum_lines() 
{
    i32 num_bars = gc.g_viz.num_bars;

    vertex_t *control_points = ARENA_ALLOC(gc.frame_arena, sizeof(vertex_t) * num_bars);   

    f32 total_width = 2.0f;   
    f32 point_spacing = total_width / (num_bars - 1);

    float min_freq = 20.0f;
    float max_freq = 20000.0f;
    float nyquist_freq = gc.g_audio.sample_rate / 2.0f;
    
    if (nyquist_freq < max_freq) {
        max_freq = nyquist_freq;
    }
    
    int max_bin = (int)((max_freq / nyquist_freq) * (SPECTRUM_BANDS_MAX - 1));
    max_bin = Clamp(max_bin, 1, SPECTRUM_BANDS_MAX - 1);
    
    i32 usable_bins = max_bin - 1;

    for (i32 i = 0; i < num_bars; i++) 
    {
        f32 x_pos = -1.0f + i * point_spacing;
        f32 frequency_ratio = (f32)i / (f32)(num_bars-1);
        i32 bin_start, bin_end;

        if (gc.g_viz.logarithmic) 
        {
            f32 bar_ratio_start = (f32)i / (f32)num_bars;
            f32 bar_ratio_end = (f32)(i + 1) / (f32)num_bars;
            
            f32 log_min = log10f(min_freq);
            f32 log_max = log10f(max_freq);
            
            f32 freq_start = powf(10.0f, LERP_F32(log_min, log_max, bar_ratio_start));
            f32 freq_end = powf(10.0f, LERP_F32(log_min, log_max, bar_ratio_end));
            
            bin_start = (int)((freq_start / max_freq) * usable_bins) + 1;
            bin_end = (int)((freq_end / max_freq) * usable_bins) + 1;
        } 
        else 
        {
            bin_start = (int)((f32)i / (f32)num_bars * usable_bins) + 1;
            bin_end = (int)((f32)(i + 1) / (f32)num_bars * usable_bins) + 1;
        }

        bin_start = Clamp(bin_start, 1, max_bin);
        bin_end = Clamp(bin_end, 1, max_bin);
        
        if (bin_end <= bin_start) {
            bin_end = bin_start + 1;
        }
        
        f32 height_sum = 0.0f;
        i32 bin_count = bin_end - bin_start;
        
        for (i32 bin = bin_start; bin < bin_end; bin++) {
            height_sum += gc.g_audio.spectrum_smoothed[bin];
        }
        
        f32 height = height_sum / (f32)bin_count;

        height *= 2.0f;

        f32 y_bottom = -1.0f;
        f32 y_pos = y_bottom + height;

        f32 base_hue = gc.g_viz.color_hue + frequency_ratio * 0.3f;
        f32 hue_shift = sinf(glfwGetTime() * gc.g_viz.color_speed + frequency_ratio * 6.28f) * 0.1f;
        f32 final_hue = base_hue + hue_shift;

        f32 saturation = 0.8f + height * 0.2f;
        f32 value = 0.4f + height * 0.6f + gc.g_viz.glow_intensity * 0.2f;

        f32 r, g, b;
        hsv_to_rgb(fmodf(final_hue, 1.0f), saturation, value, &r, &g, &b);

        control_points[i] = (vertex_t){x_pos, y_pos, r, g, b};
    }

    i32 subdivisions = 8;
    i32 curve_vertices = (num_bars - 1) * subdivisions + 1;
    
    vertex_t *vertices;
    i32 vertex_count = 0;

    if (gc.g_viz.filled_spectrum) 
    {
        i32 max_vertices = curve_vertices + 4;
        vertices = ARENA_ALLOC(gc.frame_arena, sizeof(vertex_t) * max_vertices);

        vertex_t first_curve = control_points[0];
        vertices[vertex_count++] = (vertex_t){
            -1.0f, -1.0f,
            first_curve.r * 0.3f, first_curve.g * 0.3f, first_curve.b * 0.3f
        };

        for (i32 i = 0; i < num_bars - 1; i++) 
        {
            vertex_t p0 = (i > 0) ? control_points[i - 1] : control_points[i];
            vertex_t p1 = control_points[i];
            vertex_t p2 = control_points[i + 1];
            vertex_t p3 = (i < num_bars - 2) ? control_points[i + 2] : control_points[i + 1];

            for (i32 j = 0; j < subdivisions; j++) 
            {
                f32 t = (f32)j / (f32)subdivisions;
                catmull_rom_point(t, p0, p1, p2, p3, &vertices[vertex_count++]);
            }
        }
        
        vertices[vertex_count++] = control_points[num_bars - 1];

        vertex_t last_curve = control_points[num_bars - 1];
        vertices[vertex_count++] = (vertex_t){
            1.0f, -1.0f,
            last_curve.r * 0.3f, last_curve.g * 0.3f, last_curve.b * 0.3f
        };

        spectrum_lines.vertex_count = vertex_count;
        draw_render_object_polygon(&spectrum_lines, vertices);
    }
    else 
    {
        vertices = ARENA_ALLOC(gc.frame_arena, sizeof(vertex_t) * curve_vertices);

        for (i32 i = 0; i < num_bars - 1; i++) 
        {
            vertex_t p0 = (i > 0) ? control_points[i - 1] : control_points[i];
            vertex_t p1 = control_points[i];
            vertex_t p2 = control_points[i + 1];
            vertex_t p3 = (i < num_bars - 2) ? control_points[i + 2] : control_points[i + 1];

            for (i32 j = 0; j < subdivisions; j++) 
            {
                f32 t = (f32)j / (f32)subdivisions;
                catmull_rom_point(t, p0, p1, p2, p3, &vertices[vertex_count++]);
            }
        }
        
        // Add the last point of the curve
        vertices[vertex_count++] = control_points[num_bars - 1];

        spectrum_lines.vertex_count = vertex_count;
        draw_render_object_line_strip(&spectrum_lines, vertices, 2.0f);
    }
}

void render_radial_spectrum() 
{
    int num_bars = gc.g_viz.num_bars; 
    vertex_t *vertices = ARENA_ALLOC(gc.frame_arena, sizeof(vertex_t)*num_bars * 6);  
    int vertex_idx = 0;
    
    float aspect_ratio = (float)gc.screen_width / (float)gc.screen_height;
    float scale_x = aspect_ratio > 1.0f ? 1.0f / aspect_ratio : 1.0f;
    float scale_y = aspect_ratio > 1.0f ? 1.0f : aspect_ratio;
    
    float center_x = 0.0f, center_y = 0.0f;
    float inner_radius = 0.15f; 
    float outer_radius = 0.75f;
    
    float rotation_offset = glfwGetTime() * gc.g_viz.color_speed * 0.2f;
    
    for (int i = 0; i < num_bars; i++) 
    {
        float angle_step = (2.0f * M_PI) / num_bars;
        float gap_factor = 1.0f - (gc.g_viz.bar_spacing * 0.5f); // Reduce spacing effect for circular
        float angle1 = (i * angle_step * gap_factor) + rotation_offset;
        float angle2 = ((i + 1) * angle_step * gap_factor) + rotation_offset;
        
        float frequency_ratio = (float)i / (float)num_bars;
        int freq_bin;
        
        int min_bin = 1;
        int max_bin = num_bars - 1;

        if (gc.g_viz.logarithmic) 
        {
            float min_freq = 20.0f;    
            float max_freq = 20000.0f; 

            float log_min = log10f(min_freq);
            float log_max = log10f(max_freq);
            float frequency = powf(10.0f, log_min + frequency_ratio * (log_max - log_min));
            
            freq_bin = (int)(frequency / (gc.g_audio.sample_rate / 2.0f) * num_bars);
        } else {
            freq_bin = (int)(frequency_ratio * gc.g_viz.num_bars);
        }

        freq_bin = Clamp(freq_bin, 0, num_bars - 1);
        
        f32 raw_amplitude = gc.g_audio.spectrum_smoothed[freq_bin];
        
        f32 amplitude_db = 20.0f * log10f(raw_amplitude + 1e-6f);
        
        f32 min_db = -60.0f;  
        f32 max_db = 0.0f;    
        
        f32 normalized_amplitude = (amplitude_db - min_db) / (max_db - min_db);
        normalized_amplitude = Clamp(normalized_amplitude, 0.0f, 1.0f);
        
        f32 height = powf(normalized_amplitude, 0.5f) * 1.8f;
        f32 radius = inner_radius + height * (outer_radius - inner_radius);
        
        f32 base_hue = gc.g_viz.color_hue + frequency_ratio * 0.5f; 
        f32 hue_shift = sinf(glfwGetTime() * gc.g_viz.color_speed + frequency_ratio * 8.0f) * 0.15f;
        f32 final_hue = base_hue + hue_shift;
        
        f32 saturation = 0.7f + height * 0.3f;
        f32 value = 0.3f + height * 0.7f + gc.g_viz.glow_intensity * 0.3f;
        
        f32 r, g, b;
        hsv_to_rgb(fmodf(final_hue, 1.0f), saturation, value, &r, &g, &b);
        
        float inner_x1 = center_x + (inner_radius * cosf(angle1)) * scale_x;
        float inner_y1 = center_y + (inner_radius * sinf(angle1)) * scale_y;
        float inner_x2 = center_x + (inner_radius * cosf(angle2)) * scale_x;
        float inner_y2 = center_y + (inner_radius * sinf(angle2)) * scale_y;
        float outer_x1 = center_x + (radius * cosf(angle1)) * scale_x;
        float outer_y1 = center_y + (radius * sinf(angle1)) * scale_y;
        float outer_x2 = center_x + (radius * cosf(angle2)) * scale_x;
        float outer_y2 = center_y + (radius * sinf(angle2)) * scale_y;
        
        vertices[vertex_idx] = (vertex_t){inner_x1, inner_y1, r, g, b}; vertex_idx++;
        vertices[vertex_idx] = (vertex_t){inner_x2, inner_y2, r, g, b}; vertex_idx++;
        vertices[vertex_idx] = (vertex_t){outer_x1, outer_y1, r, g, b}; vertex_idx++;
        
        vertices[vertex_idx] = (vertex_t){inner_x2, inner_y2, r, g, b}; vertex_idx++;
        vertices[vertex_idx] = (vertex_t){outer_x2, outer_y2, r, g, b}; vertex_idx++;
        vertices[vertex_idx] = (vertex_t){outer_x1, outer_y1, r, g, b}; vertex_idx++;
    }
    
    circular_spectrum.vertex_count = vertex_idx;
    
    draw_render_object(&circular_spectrum, vertices);
}

void render_waveform() 
{
    vertex_t *vertices = ARENA_ALLOC(gc.frame_arena, FFT_SIZE*sizeof(vertex_t));
    
    for (int i = 0; i < FFT_SIZE; i++) 
    {
        float x = -1.0f + 2.0f * i / FFT_SIZE;
        float y = gc.g_audio.fft_input[i] * gc.g_viz.sensitivity;
        
        y = Clamp(y,-1.0f, 1.0f);
        
        float brightness = 0.5f + fabsf(y) * 0.5f;
        vertices[i] = (vertex_t){x, y, 0.0f, brightness, 0.5f};
    }
    
    waveform.vertex_count = FFT_SIZE;
    
    draw_render_object_line_strip(&waveform,vertices,2.0f);
}

void render_progress_bar()
{
    f64 current_pos = get_audio_playback_time();
    f64 total_duration = (f64)gc.g_audio.total_samples / gc.g_audio.sample_rate;

    vertex_t *vertices = ARENA_ALLOC(gc.frame_arena, sizeof(vertex_t) * 6);   
    i32 vertex_count = 0;

    f32 y_bottom = -1.0f;
    f32 y_top = 1.0f;

    f32 x_left = -1.0f;
    f32 x_right = RANGE_CONVERT((current_pos / total_duration), 0.0f, 1.0f, -1.0f, 1.0f);

    f32 r = 0.267;
    f32 g = 0.278;
    f32 b = 0.353;

    vertices[vertex_count++] = (vertex_t){x_left,y_bottom,r,g,b};
    vertices[vertex_count++] = (vertex_t){x_right,y_bottom,r,g,b};
    vertices[vertex_count++] = (vertex_t){x_right,y_top,r,g,b};
    vertices[vertex_count++] = (vertex_t){x_left,y_bottom,r,g,b};
    vertices[vertex_count++] = (vertex_t){x_right,y_top,r,g,b};
    vertices[vertex_count++] = (vertex_t){x_left,y_top,r,g,b};

    progress_bar.vertex_count = vertex_count;

    draw_render_object(&progress_bar,  vertices);
}

void render_grid(void) 
{
    vertex_t *vertices = ARENA_ALLOC(gc.frame_arena, sizeof(vertex_t) * MAX_GRID_VERTICES);
    i32 vertex_count = 0;
    
    f32 r = 0.4f, g = 0.4f, b = 0.4f;  
    
    f32 db_values[] = {-60, -50, -40, -30, -20, -10, 0};
    i32 num_db_lines = sizeof(db_values) / sizeof(db_values[0]);
    
    for (i32 i = 0; i < num_db_lines; i++) 
    {
        f32 db = db_values[i];
        f32 min_db = -60.0f;
        f32 max_db = 0.0f;
        
        f32 normalized = NORMALIZE(db, min_db, max_db);
        
        f32 y = -1.0f + normalized * 2.0f;
        
        if (vertex_count + 2 < MAX_GRID_VERTICES) {
            vertices[vertex_count++] = (vertex_t){-1.0f, y, r, g, b};
            vertices[vertex_count++] = (vertex_t){1.0f, y, r, g, b};
        }
    }
    
    f32 max_frequency = 20000.0f;  
    
    if (gc.g_viz.logarithmic) 
    {
        f32 freq_values[] = {20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000};
        i32 num_freq_lines = sizeof(freq_values) / sizeof(freq_values[0]);
        
        for (i32 i = 0; i < num_freq_lines; i++) 
        {
            f32 freq = freq_values[i];
            
            if (freq > max_frequency) 
            {
                continue;
            }
            
            f32 min_freq = 20.0f;
            f32 log_pos = INVERSE_LERP(log10f(min_freq), log10f(max_frequency), log10f(freq));
            
            f32 x = -1.0f + log_pos * 2.0f;
            
            if (vertex_count + 2 < MAX_GRID_VERTICES) {
                vertices[vertex_count++] = (vertex_t){x, -1.0f, r, g, b};
                vertices[vertex_count++] = (vertex_t){x, 1.0f, r, g, b};
            }
        }
    } 
    else 
    {
        for (f32 freq = 0; freq <= max_frequency; freq += 2000.0f) 
        {
            f32 linear_pos = freq / max_frequency;
            f32 x = -1.0f + linear_pos * 2.0f;
            
            if (vertex_count + 2 < MAX_GRID_VERTICES) {
                vertices[vertex_count++] = (vertex_t){x, -1.0f, r, g, b};
                vertices[vertex_count++] = (vertex_t){x, 1.0f, r, g, b};
            }
        }
    }
    
    grid_lines.vertex_count = vertex_count;
    
    draw_render_object_wireframe(&grid_lines, vertices);
}

void draw_buttons()
{
    glUseProgram(buttons[0].obj.shader_program);

    mat4x4_t scale = mat_scale_const_xyz(1.0f+sinf(glfwGetTime()), 1.0f+buttons[0].h, 1.0f);

    mat4x4_t projection  = mat_orthographic(-1.0f, 1.0f, 
                                            1.0f, -1.0f,  
                                            -1.0f, 1.0f);

    mat4x4_t translate  = mat_translate((vec3f_t){buttons[0].x, buttons[0].y, 0.f});

    mat4x4_t model = mat4x4_mult(&translate, &scale);        // Apply scale first
    mat4x4_t mvp = mat4x4_mult(&projection, &model);

    setMat4(buttons[0].obj.shader_program, "transform", &mvp);
    setVec3(buttons[0].obj.shader_program, "color", &buttons[0].color);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    glBindVertexArray(buttons[0].obj.vao);
    glDrawArrays(GL_TRIANGLES, 0, 6);

    glBindVertexArray(0);
    glDisable(GL_BLEND);

    glUseProgram(0);
}

void draw_circle_aa(circle_t *circle)
{
    glUseProgram(circle->obj.shader_program);

    mat4x4_t projection  = mat_orthographic(-1.0f, 1.0f, 
                                            1.0f, -1.0f,  
                                            -1.0f, 1.0f);

    setMat4(circle->obj.shader_program, "projection", &projection);
    setVec3(circle->obj.shader_program, "color", &circle->color);
    setFloat(circle->obj.shader_program, "radius",  sinf(glfwGetTime()));
    setFloat2(circle->obj.shader_program, "position", circle->x, circle->y);
    setFloat2(circle->obj.shader_program, "resolution", gc.screen_width, gc.screen_height);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    glBindVertexArray(circle->obj.vao);
    glDrawArrays(GL_TRIANGLES, 0, 6);

    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glUseProgram(0);
}

void draw_spectrum()
{
    GLuint current_program;
    switch (gc.g_viz.viz_mode) 
    {
        case 0: 
            current_program = spectrum_bars.shader_program;
            break;
        case 1:
            current_program = waveform.shader_program;
            break;
        case 2:
            current_program = circular_spectrum.shader_program;
            break;
        default:
            current_program = spectrum_bars.shader_program;
            break;
    }
        
    glUseProgram(current_program);

    mat4x4_t projection = mat_orthographic(
        -1.0f, 1.0f, 
        -1.0f, 1.0f,  
        -1.0f, 1.0f              
    );

    setMat4(current_program, "uProjection", &projection);
    setFloat(current_program, "uTime", (float)glfwGetTime());
    setFloat2(current_program, "uResolution", (float)gc.screen_width, (float)gc.screen_height);
    
    float avg_amplitude = 0.0f;
    for (int i = 0; i < 32; i++) {
        avg_amplitude += gc.g_audio.spectrum_smoothed[i];
    }
    avg_amplitude /= 32.0f;
    
    setFloat(current_program, "uAmplitude", avg_amplitude);
    
    if (gc.g_viz.viz_mode == 0) 
    {
        setInt(current_program, "uBarCount", gc.g_viz.num_bars);
    }
    
    render_progress_bar();
    
    PROFILE("Viz time")
    {
        switch (gc.g_viz.viz_mode) 
        {
            case 0: 
                render_spectrum_bars(); 
                break;
            case 1:
                render_waveform();
                break;
            case 2: 
                render_radial_spectrum(); 
                break;
            case 3: 
                render_spectrum_lines(); 
                break;
        }
    }

    render_grid();
    
    if(gc.g_viz.color_cycle){
        gc.g_viz.color_hue += 0.001f * gc.g_viz.color_speed;
        if (gc.g_viz.color_hue > 1.0f) 
        gc.g_viz.color_hue -= 1.0f;
    }

    glUseProgram(0);
}

void render_all(void)
{
    clear_background(0.157f, 0.165f, 0.212f, 1.0f);

    glDepthMask(GL_FALSE);
    
    PROFILE("Draw Shit")
    {
        draw_spectrum();
        // draw_buttons();
        // draw_circle_aa(&circle_test);
    }

    glDepthMask(GL_TRUE);
}

void update_all()
{
    update_fps();

    animation_update(gc.dt);

    static bool reached_top = false;
    static bool reached_bottom = false;

    if(gc.g_audio.mode == AUDIO_MODE_DEBUG)
    {
        f32 y;
        animation_get((u64)&gc.g_audio.audio_dbg_freq, &gc.g_audio.audio_dbg_freq, &y);

        if(gc.g_audio.audio_dbg_freq>=17900.0f && !reached_top)
        {
            animation_start((u64)&gc.g_audio.audio_dbg_freq, 18000.0f, 0.0f, 20.0f, 0.0f, 15.0f, EASE_IN_OUT_CUBIC);
            reached_bottom = false;
            reached_top = true;
        }
        else if(gc.g_audio.audio_dbg_freq <= 25.0f && !reached_bottom)
        {
            animation_start((u64)&gc.g_audio.audio_dbg_freq, 20.0, 0.0f, 18000.0f, 0.0f, 15.0f, EASE_IN_OUT_CUBIC);
            reached_top = false;
            reached_bottom = true;
        }
    }

    update_audio_analysis();
}

bool init_all(u32 window_width, u32 window_height, const char *title)
{
    /* Window stuff */
    gc.screen_width = window_width;
    gc.screen_height = window_height;

    gc.window = create_window(gc.screen_width, gc.screen_height, title);
    
    set_dark_mode(gc.window);
    set_window_icon("..\\Resources\\icon.png");
    glfwSetCursor(gc.window, gc.hand_cursor);

    /* Memory Management */
    gc.frame_arena = arena_new();
    
    (void)ARENA_ALLOC(gc.frame_arena, MB(10));
    arena_reset(gc.frame_arena);
    
    /* Timing */
    init_time();
    
    
    /* Profiler */
    prof_init();

    /* Flags */
    gc.running     = true;
    gc.resize      = true;
    gc.rescale     = true;
    gc.render      = true;
    gc.dock        = false;
    gc.profile     = false;
    gc.changed     = true;
    
    init_viz_params();

    init_audio("..\\Resources\\NastyTrax - Kick Knocks Demo.mp3");

    init_render_object(&waveform, FFT_SIZE, 
                      "..\\shaders\\vs.glsl", "..\\shaders\\fs.glsl");
        
    init_render_object(&spectrum_bars, SPECTRUM_BANDS_MAX * 12, 
                      "..\\shaders\\vs.glsl", "..\\shaders\\fs.glsl");    

    init_render_object(&spectrum_lines, SPECTRUM_BANDS_MAX,  
                      "..\\shaders\\vs.glsl", "..\\shaders\\fs.glsl");    

    init_render_object(&circular_spectrum, SPECTRUM_BANDS_MAX * 6,
                      "..\\shaders\\vs.glsl", "..\\shaders\\fs.glsl");

    init_render_object(&progress_bar, 6,
                      "..\\shaders\\vs.glsl", "..\\shaders\\fs.glsl");

    init_grid();
    init_buttons();

    circle_test.obj = init_circle("..\\shaders\\circle_vs.glsl", "..\\shaders\\circle_fs.glsl");
    circle_test.rad = 0.3f;
    circle_test.x = 0.0f;
    circle_test.y = 0.0f;
    circle_test.color = HEX_TO_VEC3_NORMALIZED(0x56c7f4);

    return true;
}

int main(void)
{   
    init_all(WINDOW_WIDTH ,WINDOW_HEIGHT, "Spectrum Analyzer");

    while(!glfwWindowShouldClose((GLFWwindow*)gc.window))
    {
        poll_events();
        
        PROFILE("Updating all")
        {
            update_all();
        }

        PROFILE("Rendering all")
        {
            render_all();
        }

        present_frame();

        arena_reset(gc.frame_arena);

        prof_sort_results();
        prof_record_results();
        // prof_print_results();
        prof_reset();
    }
    
    cleanup_audio();
    
    return 0;
}