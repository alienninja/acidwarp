/* ACID WARP (c)Copyright 1992, 1993 by Noah Spurrier
 * All Rights reserved. Private Proprietary Source Code by Noah Spurrier
 * Ported to Linux by Steven Wills
 */
#ifndef DBG_PRINT
#define DBG_PRINT(...)
#endif

// --- Acidwarp Modernization Constants ---
#define PALETTE_SIZE 256
#define COLOR_CHANNELS 3
#define MAX_UNIQUE_INDICES 10
#define MAX_COLOR_VALUE 255
#define BUFFER_DEBUG_PRINT_COUNT 32

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <SDL2/SDL.h>
#include <sys/time.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>

#include "warp_text.h"
#include "handy.h"
#include "acidwarp.h"
#include "lut.h"
#include "bit_map.h"
#include "image.h"
#include "palinit.h"
#include "rolnfade.h"
#include "renderer_gl.h"

// Renderer selection enum
typedef enum { RENDERER_SDL, RENDERER_OPENGL } RendererType;
static RendererType renderer_type = RENDERER_SDL;

// Parse renderer flag
void parse_renderer_flag(int argc, char *argv[]) {
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--renderer=opengl") == 0) {
            renderer_type = RENDERER_OPENGL;
        } else if (strcmp(argv[i], "--renderer=sdl") == 0) {
            renderer_type = RENDERER_SDL;
        }
    }
}

// Forward declarations
void restoreOldVideoMode(void);

// Modern input state (must be before any function that uses them)
bool is_paused = false;
bool palette_locked = false;
bool is_running = true;
bool skip_image = false;
bool new_palette_requested = false;
bool fade_dir = true;

static const int ROTATION_DELAY_DEFAULT = 30000;
static const int LOGO_TIME_DEFAULT = 4;
static const int IMAGE_TIME_DEFAULT = 20;

int ROTATION_DELAY = ROTATION_DELAY_DEFAULT;
int logo_time = LOGO_TIME_DEFAULT, image_time = IMAGE_TIME_DEFAULT;
int XMax = 0, YMax = 0;
uint8_t *buf_graf = NULL;
int FadeCompleteFlag = 0; /* int: shared with rolnfade.c */

// SDL2 globals
SDL_Window *window = NULL;
SDL_Renderer *renderer = NULL;
SDL_Texture *texture = NULL;

// Helper to process SDL events and handle quit
void handle_sdl_events(void) {
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        if (event.type == SDL_QUIT) {
            restoreOldVideoMode();
            exit(0);
        } else if (event.type == SDL_KEYDOWN) {
            SDL_Keycode key = event.key.keysym.sym;
            if (key == SDLK_q || key == SDLK_ESCAPE) {
                restoreOldVideoMode();
                exit(0);
            } else if (key == SDLK_SPACE || key == SDLK_p) {
                is_paused = !is_paused;
            } else if (key == SDLK_n) {
                skip_image = true;
            } else if (key == SDLK_l) {
                palette_locked = !palette_locked;
            } else if (key == SDLK_f) {
                /* Toggle fullscreen */
                Uint32 flags = SDL_GetWindowFlags(window);
                if (flags & SDL_WINDOW_FULLSCREEN_DESKTOP) {
                    SDL_SetWindowFullscreen(window, 0);
                } else {
                    SDL_SetWindowFullscreen(window, SDL_WINDOW_FULLSCREEN_DESKTOP);
                }
            } else if (key == SDLK_h) {
                printf("Hotkeys: [SPACE]=Pause [N]=Next [L]=Lock [F]=Fullscreen [ESC]=Quit\n");
            }
        }
    }
}

#ifdef DEBUG
void debug_print_palette(const uint8_t *palette) {
    printf("MainPalArray (first 5 colors):\n");
    for (int i = 0; i < 5; ++i) {
        printf("%3d: R=%3d G=%3d B=%3d\n", i, palette[i*COLOR_CHANNELS+0], palette[i*COLOR_CHANNELS+1], palette[i*COLOR_CHANNELS+2]);
    }
}

void debug_print_palette_range(const uint8_t *palette, int start, int end) {
    printf("Palette entries [%d..%d]:\n", start, end);
    for (int i = start; i <= end; ++i) {
        printf("  idx=%3d: R=%3d G=%3d B=%3d\n", i, palette[i*COLOR_CHANNELS+0], palette[i*COLOR_CHANNELS+1], palette[i*COLOR_CHANNELS+2]);
    }
}

void debug_print_buffer(const uint8_t *buf, int width, int height) {
    printf("buf_graf (first %d values): ", BUFFER_DEBUG_PRINT_COUNT);
    for (int i = 0; i < BUFFER_DEBUG_PRINT_COUNT && i < width * height; ++i) {
        printf("%3d ", buf[i]);
    }
    printf("\n");
}

void debug_print_palette_indices(const uint8_t *palette, const uint8_t *indices, int num_indices) {
    printf("Palette values for buf_graf indices (first %d):\n", num_indices);
    for (int i = 0; i < num_indices; ++i) {
        int idx = indices[i];
        printf("  idx=%3d: R=%3d G=%3d B=%3d\n", idx, palette[idx*COLOR_CHANNELS+0], palette[idx*COLOR_CHANNELS+1], palette[idx*COLOR_CHANNELS+2]);
    }
}
#endif // DEBUG

#ifdef DEBUG
#define CALL_DEBUG_PALETTE_RANGE(pal, start, end) debug_print_palette_range((pal), (start), (end))
#define CALL_DEBUG_PALETTE(pal) debug_print_palette((pal))
#define CALL_DEBUG_BUFFER(buf, w, h) debug_print_buffer((buf), (w), (h))
#define CALL_DEBUG_PALETTE_INDICES(pal, idx, n) debug_print_palette_indices((pal), (idx), (n))
#else
#define CALL_DEBUG_PALETTE_RANGE(pal, start, end)
#define CALL_DEBUG_PALETTE(pal)
#define CALL_DEBUG_BUFFER(buf, w, h)
#define CALL_DEBUG_PALETTE_INDICES(pal, idx, n)
#endif

void printStrArray(char *strArray[])
{
  /* Prints an array of strings.  The array is terminated with a null string.     */
  char **strPtr;
  
  for (strPtr = strArray; **strPtr; ++strPtr)
    printf ("%s", *strPtr);
}

void setNewVideoMode(void) {}

// Window size defaults
int window_width = 319;
int window_height = 199;
int fullscreen = 0;

int userOptionImageFuncNum = -1; // -1 means random; can be set via --image-func argument

void parse_args(int argc, char *argv[]) {
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--width") == 0 && i+1 < argc) {
            window_width = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--height") == 0 && i+1 < argc) {
            window_height = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--fullscreen") == 0) {
            fullscreen = 1;
        } else if ((strcmp(argv[i], "--image-func") == 0 || strcmp(argv[i], "-f") == 0) && i+1 < argc) {
            userOptionImageFuncNum = atoi(argv[++i]);
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            printf("Usage: %s [--width N] [--height N] [--fullscreen] [--image-func N]\n", argv[0]);
            exit(0);
        }
    }
}

void print_fps(double fps) {
    printf("FPS: %.2f\n", fps);
}

// Helper for frame timing
long long current_time_ms() {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (long long)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

void handle_sigint(int sig) {
    restoreOldVideoMode();
    printf("\nExiting on Ctrl-C (SIGINT)\n");
    exit(0);
}

void main (int argc, char *argv[])
{
  int imageFuncList[NUM_IMAGE_FUNCTIONS];
  int paletteTypeNum = 0, userPaletteTypeNumOptionFlag = FALSE;
  int imageFuncListIndex=0;
  time_t ltime, mtime;

  parse_args(argc, argv);
  parse_renderer_flag(argc, argv);
  if (renderer_type == RENDERER_OPENGL) {
        renderer_gl_parse_flags(argc, argv);
        RendererGLConfig gl_cfg = { .width = window_width, .height = window_height };
        if (!renderer_gl_init(&gl_cfg)) {
            fprintf(stderr, "Failed to initialize OpenGL renderer.\n");
            exit(1);
        }
        /* Classic intro (Noah's face) */
        uint8_t *intro_buf = (uint8_t*)malloc(window_width * window_height);
        uint8_t intro_palette[PALETTE_SIZE * COLOR_CHANNELS];
        initPalArray(intro_palette, RGBW_LIGHTNING_PAL);
        writeBitmapImageToArray(intro_buf, NOAHS_FACE, window_width, window_height);
        renderer_gl_show_intro(intro_buf, intro_palette, window_width, window_height, 7000); // 7 seconds or until keypress
        free(intro_buf);
        renderer_gl_mainloop();
        return;
    }

  printf("Hotkeys: [p/SPACE]=Pause [n]=Next [l]=Lock [q/ESC]=Quit\n");

  RANDOMIZE();
  
  /* Default options */
  userPaletteTypeNumOptionFlag = 0;       /* User Palette option is OFF */
  
  printf ("\nPlease wait...\n"
	  "\n\n*** Press Control-C to exit the program at any time. ***\n");
  printf ("\n\n%s\n", VERSION);
  
  graphicsinit();

  uint8_t MainPalArray [PALETTE_SIZE * COLOR_CHANNELS];
  uint8_t TargetPalArray [PALETTE_SIZE * COLOR_CHANNELS];
  initPalArray(MainPalArray, RGBW_LIGHTNING_PAL);
  CALL_DEBUG_PALETTE_RANGE(MainPalArray, 0, 8);
  CALL_DEBUG_PALETTE_RANGE(MainPalArray, 0, 19);
  CALL_DEBUG_PALETTE_RANGE(MainPalArray, 236, 255);
  initPalArray(TargetPalArray, RGBW_LIGHTNING_PAL);

  writeBitmapImageToArray(buf_graf, NOAHS_FACE, XMax, YMax);

  if (logo_time != 0) {
    /* show the logo for a while */
    static Uint32 *rgb_frame = NULL;
    if (!rgb_frame) rgb_frame = (Uint32 *)malloc(XMax * YMax * sizeof(Uint32));
    CALL_DEBUG_PALETTE_RANGE(MainPalArray, 0, 8);
    convert_8bit_to_32bit(buf_graf, rgb_frame, XMax, YMax, MainPalArray);
    SDL_UpdateTexture(texture, NULL, rgb_frame, XMax * 4);
    SDL_RenderClear(renderer);
    SDL_RenderCopy(renderer, texture, NULL, NULL);
    SDL_RenderPresent(renderer);
    ltime=time(NULL);
    mtime=ltime + logo_time;
    for(;;) {
      handle_sdl_events();
      processinput();
      if(is_running)
        rollMainPalArrayAndLoadDACRegs(MainPalArray);
      if(skip_image)
        break;
      ltime=time(NULL);
      if(ltime>mtime) 
        break; 
      // Render updated palette/animation
      CALL_DEBUG_PALETTE_RANGE(MainPalArray, 0, 8);
      convert_8bit_to_32bit(buf_graf, rgb_frame, XMax, YMax, MainPalArray);
      SDL_UpdateTexture(texture, NULL, rgb_frame, XMax * 4);
      SDL_RenderClear(renderer);
      SDL_RenderCopy(renderer, texture, NULL, NULL);
      SDL_RenderPresent(renderer);
      usleep(ROTATION_DELAY);
    }
    while(!FadeCompleteFlag) {
      handle_sdl_events();
      processinput();
      if(is_running)
        rolNFadeBlkMainPalArrayNLoadDAC(MainPalArray);
      if(skip_image)
        break;
      // Render fade
      CALL_DEBUG_PALETTE_RANGE(MainPalArray, 0, 8);
      convert_8bit_to_32bit(buf_graf, rgb_frame, XMax, YMax, MainPalArray);
      SDL_UpdateTexture(texture, NULL, rgb_frame, XMax * 4);
      SDL_RenderClear(renderer);
      SDL_RenderCopy(renderer, texture, NULL, NULL);
      SDL_RenderPresent(renderer);
      usleep(ROTATION_DELAY);
    }
    FadeCompleteFlag=!FadeCompleteFlag;
  } 
  
  skip_image = false;
  makeShuffledList(imageFuncList, NUM_IMAGE_FUNCTIONS);

  long long frame_count = 0;
  long long last_fps_time = current_time_ms();
  int frames_this_sec = 0;

  signal(SIGINT, handle_sigint);

  static Uint32 *pixel_buffer = NULL;
  static int pixel_buffer_size = 0;
  int required_size = XMax * YMax;
  if (!pixel_buffer || pixel_buffer_size != required_size) {
      if (pixel_buffer) free(pixel_buffer);
      pixel_buffer = (Uint32*)malloc(required_size * sizeof(Uint32));
      pixel_buffer_size = required_size;
  }

  for(;;) {
    handle_sdl_events();
    if (is_paused) {
        SDL_Delay(10);
        continue;
    }
    /* move to the next image */
    if (++imageFuncListIndex >= NUM_IMAGE_FUNCTIONS)
      {
	imageFuncListIndex = 0;
	makeShuffledList(imageFuncList, NUM_IMAGE_FUNCTIONS);
      }

    /* install a new image */
    int gen_ok = generate_image(
           (userOptionImageFuncNum < 0) ? 
           imageFuncList[imageFuncListIndex] : 
           userOptionImageFuncNum, 
           buf_graf, XMax/2, YMax/2, XMax, YMax, MAX_COLOR_VALUE);
    CALL_DEBUG_BUFFER(buf_graf, XMax+1, YMax+1);
    // Collect first 10 unique indices from buf_graf
    uint8_t unique_indices[MAX_UNIQUE_INDICES];
    int num_unique = 0;
    bool seen[256] = {0};
    for (int i = 0; i < MAX_UNIQUE_INDICES && i < XMax*YMax; ++i) {
        int idx = buf_graf[i];
        if (!seen[idx]) {
            unique_indices[num_unique++] = idx;
            seen[idx] = true;
            if (num_unique == MAX_UNIQUE_INDICES) break;
        }
    }
    CALL_DEBUG_PALETTE_INDICES(MainPalArray, unique_indices, num_unique);
    CALL_DEBUG_PALETTE_RANGE(MainPalArray, 0, 8);
    CALL_DEBUG_PALETTE_RANGE(MainPalArray, 0, 19);
    CALL_DEBUG_PALETTE_RANGE(MainPalArray, 236, 255);
    if (gen_ok != 0) {
        printf("[WARN] generate_image failed, drawing fallback pattern\n");
        for (int y = 0; y < YMax; ++y) for (int x = 0; x < XMax; ++x)
            buf_graf[y*XMax+x] = (x+y)%256;
    } else {
        printf("[INFO] generate_image succeeded\n");
    }
    CALL_DEBUG_BUFFER(buf_graf, XMax+1, YMax+1);
    CALL_DEBUG_PALETTE_INDICES(MainPalArray, buf_graf, 32);
    convert_8bit_to_32bit(buf_graf, pixel_buffer, XMax, YMax, MainPalArray);
    SDL_UpdateTexture(texture, NULL, pixel_buffer, XMax * sizeof(Uint32));
    SDL_RenderClear(renderer);
    SDL_RenderCopy(renderer, texture, NULL, NULL);
    SDL_RenderPresent(renderer);
    frame_count++;
    frames_this_sec++;
    long long now = current_time_ms();
    if (now - last_fps_time >= 1000) {
        print_fps(frames_this_sec * 1000.0 / (now - last_fps_time));
        frames_this_sec = 0;
        last_fps_time = now;
    }

    /* create new palette */
    paletteTypeNum = RANDOM(NUM_PALETTE_TYPES +1);
    initPalArray(TargetPalArray, paletteTypeNum);
    CALL_DEBUG_PALETTE_RANGE(TargetPalArray, 0, 19);
    CALL_DEBUG_PALETTE_RANGE(TargetPalArray, 236, 255);

    /* this is the fade in */
    while(!FadeCompleteFlag) {
      handle_sdl_events();
      if (is_paused) { SDL_Delay(10); continue; }
      processinput();
      if(is_running)
        rolNFadeMainPalAryToTargNLodDAC(MainPalArray,TargetPalArray);
      if(skip_image)
        break;
      convert_8bit_to_32bit(buf_graf, pixel_buffer, XMax, YMax, MainPalArray);
      SDL_UpdateTexture(texture, NULL, pixel_buffer, XMax * sizeof(Uint32));
      SDL_RenderClear(renderer);
      SDL_RenderCopy(renderer, texture, NULL, NULL);
      SDL_RenderPresent(renderer);
      usleep(ROTATION_DELAY);
    }

    FadeCompleteFlag=!FadeCompleteFlag;
    ltime = time(NULL);
    mtime = ltime + image_time;

    CALL_DEBUG_PALETTE_RANGE(MainPalArray, 0, 8);
    CALL_DEBUG_PALETTE_RANGE(MainPalArray, 0, 19);
    CALL_DEBUG_PALETTE_RANGE(MainPalArray, 236, 255);

    /* rotate the palette for a while */
    for(;;) {
      handle_sdl_events();
      if (is_paused) { SDL_Delay(10); continue; }
      processinput();
      if(is_running)
        rollMainPalArrayAndLoadDACRegs(MainPalArray);
      if(skip_image)
        break;
      if(new_palette_requested) {
        newpal();
        new_palette_requested = false;
      }
      ltime=time(NULL);
      if((ltime>mtime) && !palette_locked)
        break;
      convert_8bit_to_32bit(buf_graf, pixel_buffer, XMax, YMax, MainPalArray);
      SDL_UpdateTexture(texture, NULL, pixel_buffer, XMax * sizeof(Uint32));
      SDL_RenderClear(renderer);
      SDL_RenderCopy(renderer, texture, NULL, NULL);
      SDL_RenderPresent(renderer);
      usleep(ROTATION_DELAY);
    }

    /* fade out */
    while(!FadeCompleteFlag) {
      handle_sdl_events();
      if (is_paused) { SDL_Delay(10); continue; }
      processinput();
      if(is_running)
        if (fade_dir)
          rolNFadeBlkMainPalArrayNLoadDAC(MainPalArray);
        else
          rolNFadeWhtMainPalArrayNLoadDAC(MainPalArray);
      convert_8bit_to_32bit(buf_graf, pixel_buffer, XMax, YMax, MainPalArray);
      SDL_UpdateTexture(texture, NULL, pixel_buffer, XMax * sizeof(Uint32));
      SDL_RenderClear(renderer);
      SDL_RenderCopy(renderer, texture, NULL, NULL);
      SDL_RenderPresent(renderer);
      usleep(ROTATION_DELAY);
    }
    CALL_DEBUG_PALETTE_RANGE(MainPalArray, 0, 8);
    CALL_DEBUG_PALETTE_RANGE(MainPalArray, 0, 19);
    CALL_DEBUG_PALETTE_RANGE(MainPalArray, 236, 255);
    FadeCompleteFlag=!FadeCompleteFlag;
    skip_image = false;
  }
  /* exit */
  printStrArray(Command_summary_string);
  printf("%s\n", VERSION);
  restoreOldVideoMode();
}

/* ------------------------END MAIN----------------------------------------- */

void newpal()
{
  int paletteTypeNum;
  
  paletteTypeNum = RANDOM(NUM_PALETTE_TYPES +1);
  uint8_t MainPalArray [PALETTE_SIZE * COLOR_CHANNELS];
  initPalArray(MainPalArray, paletteTypeNum);
  CALL_DEBUG_PALETTE_RANGE(MainPalArray, 0, 8);
  CALL_DEBUG_PALETTE_RANGE(MainPalArray, 0, 19);
  CALL_DEBUG_PALETTE_RANGE(MainPalArray, 236, 255);
}

int checkinput()
{
  // Removed all legacy DOS/keyboard input code
  /* default case */
  return 0;
}

void processinput()
{
  switch(checkinput())
    {
    case 1:
      if(is_running)
	is_running = false;
      else
	is_running = true;
      break;
    case 2:
      skip_image = true;
      break;
    case 3:
      exit(0);
      break;
    case 4:
      new_palette_requested = true;
      break;
    case 5:
      if(palette_locked)
	palette_locked = false;
      else
	palette_locked = true;
      break;
    case 6:
      ROTATION_DELAY = ROTATION_DELAY - 5000;
      if (ROTATION_DELAY < 0)
	ROTATION_DELAY = 0;
      break;
    case 7:
      ROTATION_DELAY = ROTATION_DELAY + 5000;
      break;
    }
}

void graphicsinit(void)
{
  XMax = window_width;
  YMax = window_height;
  buf_graf = (uint8_t *)malloc(XMax * YMax); // Store image as 8-bit for algorithm

  // SDL2 window/renderer/texture
  SDL_Init(SDL_INIT_VIDEO);
  Uint32 win_flags = 0;
  if (fullscreen) win_flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
  window = SDL_CreateWindow("Acidwarp", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, XMax, YMax, win_flags);
  renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
  texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, XMax, YMax);
}

void restoreOldVideoMode(void) {
  if (texture) SDL_DestroyTexture(texture);
  if (renderer) SDL_DestroyRenderer(renderer);
  if (window) SDL_DestroyWindow(window);
  SDL_Quit();
}
