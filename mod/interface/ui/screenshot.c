// F12 saves a screenshot: the next frame after the key press, as a BMP file in the
// `screenshots` folder of the game. A HUD line then shows the file path for a few seconds. The
// screenshots have no setting. The mod queues its HUD text in each frame for the next one, and
// queues none in the frame of the key press. The saved frame therefore has no mod HUD text.
#include <stdbool.h>
#include <stdio.h>
#include <windows.h>
#include <ddraw.h>

#include "mod.h"
#include "interface.h"
#include "overlay.h"
#include "frame_dc.h"

#define KEY_DOWN_BIT 0x8000        // high bit of `GetAsyncKeyState()`: key held down
#define SCREENSHOT_FOLDER_NAME "screenshots"
#define MAX_NAME_NUMBER 100                       // last `_N` suffix for files of the same second
#define BITMAP_FILE_TYPE 0x4d42                   // "BM" as a little-endian 16-bit value
#define BYTES_PER_PIXEL 3                         // 24-bit color, blue, green, red
#define ROW_ALIGNMENT 4                           // BMP rows start on 4-byte boundaries
#define MESSAGE_DURATION_MILLISECONDS 3000        // display time of the "saved" message
#define MESSAGE_ROW_INDEX 4                       // HUD row below the status and key lines
#define MESSAGE_SIZE (MAX_PATH + 32)              // path plus the message text around it
#define TIME_TEXT_SIZE 32
#define NUMBER_TEXT_SIZE 16

// Frame copy in a GDI bitmap. `pixels` points into the bitmap memory, with bottom-up rows of
// `row_byte_count` bytes each, padding included.
typedef struct {
    HBITMAP bitmap;
    const BYTE *pixels;
    int width;
    int height;
    int row_byte_count;
} FrameCopy;

static bool was_key_down;
static bool is_save_pending;        // key pressed in the last frame, frame not saved yet
static char message[MESSAGE_SIZE];
// `GetTickCount64()` tick count when the message disappears.
static ULONGLONG message_end_milliseconds;


// `is_screenshot_key_pressed` returns true once per press of the screenshot key, and only while
// the game window is in front. Otherwise, F12 in another program would take a screenshot too.
static bool is_screenshot_key_pressed(void) {
    bool is_key_down = ((uint16_t)GetAsyncKeyState(SCREENSHOT_KEY) & KEY_DOWN_BIT) != 0;
    bool is_new_press = is_key_down && !was_key_down;
    was_key_down = is_key_down;
    if (!is_new_press)
        return false;
    DWORD process_id = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &process_id);
    return process_id == GetCurrentProcessId();
}


// `get_row_byte_count` returns the byte count of one bitmap row of `width` pixels, padding
// included.
static int get_row_byte_count(int width) {
    int pixel_bytes = width * BYTES_PER_PIXEL;
    return (pixel_bytes + ROW_ALIGNMENT - 1) / ROW_ALIGNMENT * ROW_ALIGNMENT;
}


// `make_bitmap_header` describes an uncompressed 24-bit bitmap of the given size, for both the
// GDI copy and the BMP file. A positive height means bottom-up rows.
static BITMAPINFOHEADER make_bitmap_header(int width, int height) {
    BITMAPINFOHEADER header = {
        .biSize = sizeof header,
        .biWidth = width,
        .biHeight = height,
        .biPlanes = 1,
        .biBitCount = BYTES_PER_PIXEL * 8,
        .biCompression = BI_RGB,
        .biSizeImage = (DWORD)(get_row_byte_count(width) * height),
    };
    return header;
}


// `copy_frame` copies the render buffer of the game context into a 24-bit bitmap through GDI,
// at any screen color depth. On success, the caller owns `frame->bitmap`.
static bool copy_frame(void *context, FrameCopy *frame) {
    FrameDc frame_dc;
    if (!overlay_open_frame_dc(context, &frame_dc)) {
        mod_write_log("screenshot: failed: no render buffer, or no device context of it");
        return false;
    }
    IDirectDrawSurface7 *surface = frame_dc.surface;
    DDSURFACEDESC2 description = {
        .dwSize = sizeof description,
    };
    HRESULT result = surface->lpVtbl->GetSurfaceDesc(surface, &description);
    if (FAILED(result)) {
        overlay_close_frame_dc(&frame_dc);
        mod_write_log("screenshot: failed: no size of the render buffer (0x%08lx)",
                      (unsigned long)result);
        return false;
    }

    // A DIB section gives direct access to the copied pixels, and they go into the file unchanged.
    HDC surface_dc = frame_dc.dc;
    frame->width = (int)description.dwWidth;
    frame->height = (int)description.dwHeight;
    frame->row_byte_count = get_row_byte_count(frame->width);
    BITMAPINFO bitmap_info = {
        .bmiHeader = make_bitmap_header(frame->width, frame->height),
    };
    void *pixels = NULL;
    frame->bitmap = CreateDIBSection(surface_dc, &bitmap_info, DIB_RGB_COLORS, &pixels, NULL, 0);
    HDC memory_dc = CreateCompatibleDC(surface_dc);
    bool is_copied = false;
    if (frame->bitmap && memory_dc) {
        HGDIOBJ old_bitmap = SelectObject(memory_dc, frame->bitmap);
        is_copied =
            BitBlt(memory_dc, 0, 0, frame->width, frame->height, surface_dc, 0, 0, SRCCOPY);
        SelectObject(memory_dc, old_bitmap);
    }
    if (memory_dc)
        DeleteDC(memory_dc);
    overlay_close_frame_dc(&frame_dc);

    // GDI can batch its drawing. Without the flush, the bitmap memory could still miss the copy.
    GdiFlush();
    frame->pixels = pixels;
    if (!is_copied) {
        mod_write_log("screenshot: failed: the frame could not be copied (%dx%d)", frame->width,
                      frame->height);
        if (frame->bitmap)
            DeleteObject(frame->bitmap);
        return false;
    }
    return true;
}


// `create_screenshot_file` creates a new file named after the local time, such as
// `screenshots\gc_2026-01-31_18-05-09.bmp`, and writes its path to `path`. It never overwrites a
// file: later screenshots of the same second get the suffixes `_2` to `_100`.
static HANDLE create_screenshot_file(char *path, size_t path_size) {
    // `CreateDirectoryA()` fails once the folder exists, and that failure is harmless. Any other
    // failure shows up when the file is created.
    char folder_path[MAX_PATH];
    snprintf(folder_path, sizeof folder_path, "%s%s", mod_get_game_folder_path(),
             SCREENSHOT_FOLDER_NAME);
    CreateDirectoryA(folder_path, NULL);
    SYSTEMTIME now;
    GetLocalTime(&now);
    char time_text[TIME_TEXT_SIZE];
    snprintf(time_text, sizeof time_text, "%04d-%02d-%02d_%02d-%02d-%02d", now.wYear, now.wMonth,
             now.wDay, now.wHour, now.wMinute, now.wSecond);

    // Only an existing name moves on to the next suffix. Any other error ends the search and
    // stays in `GetLastError()` for the log.
    for (int name_number = 1; name_number <= MAX_NAME_NUMBER; name_number++) {
        char number_text[NUMBER_TEXT_SIZE] = "";
        if (name_number > 1)
            snprintf(number_text, sizeof number_text, "_%d", name_number);
        snprintf(path, path_size, "%s\\gc_%s%s.bmp", folder_path, time_text, number_text);
        HANDLE file =
            CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (file != INVALID_HANDLE_VALUE || GetLastError() != ERROR_FILE_EXISTS)
            return file;
    }
    return INVALID_HANDLE_VALUE;
}


// `write_bytes` writes `size` bytes and returns true only when all of them were written.
static bool write_bytes(HANDLE file, const void *data, DWORD size) {
    DWORD written_size = 0;
    return WriteFile(file, data, size, &written_size, NULL) && written_size == size;
}


// `write_bitmap_file` writes `frame` as a BMP file: file header, bitmap header, then the pixel
// rows exactly as GDI stored them.
static bool write_bitmap_file(HANDLE file, const FrameCopy *frame) {
    BITMAPINFOHEADER bitmap_header = make_bitmap_header(frame->width, frame->height);
    DWORD pixels_offset = sizeof(BITMAPFILEHEADER) + sizeof bitmap_header;
    BITMAPFILEHEADER file_header = {
        .bfType = BITMAP_FILE_TYPE,
        .bfSize = pixels_offset + bitmap_header.biSizeImage,
        .bfOffBits = pixels_offset,
    };
    bool is_written = write_bytes(file, &file_header, sizeof file_header);
    is_written = is_written && write_bytes(file, &bitmap_header, sizeof bitmap_header);
    return is_written && write_bytes(file, frame->pixels, bitmap_header.biSizeImage);
}


// `save_screenshot` saves the current frame to a new file and sets the message that shows its
// path. The log gets the path, or the reason of a failure.
static void save_screenshot(void *context) {
    FrameCopy frame;
    if (!copy_frame(context, &frame))
        return;

    // A partly written file is deleted; otherwise, it would remain as a broken picture.
    char path[MAX_PATH];
    HANDLE file = create_screenshot_file(path, sizeof path);
    if (file == INVALID_HANDLE_VALUE) {
        mod_write_log("screenshot: failed: cannot create a file in %s%s (error %lu)",
                      mod_get_game_folder_path(), SCREENSHOT_FOLDER_NAME, GetLastError());
    } else if (!write_bitmap_file(file, &frame)) {
        mod_write_log("screenshot: failed: cannot write %s (error %lu)", path, GetLastError());
        CloseHandle(file);
        DeleteFileA(path);
    } else {
        CloseHandle(file);
        mod_write_log("screenshot: %s (%dx%d)", path, frame.width, frame.height);
        snprintf(message, sizeof message, "Screenshot saved to %s", path);
        message_end_milliseconds = GetTickCount64() + MESSAGE_DURATION_MILLISECONDS;
    }
    DeleteObject(frame.bitmap);
}


// `queue_message` queues the "saved" message for the HUD until its display time has passed.
static void queue_message(void) {
    if (GetTickCount64() >= message_end_milliseconds)
        return;

    // Empty rows keep the message below the status and key lines of the mod HUD.
    const char *lines[MESSAGE_ROW_INDEX + 1];
    for (int row_index = 0; row_index < MESSAGE_ROW_INDEX; row_index++)
        lines[row_index] = "";
    lines[MESSAGE_ROW_INDEX] = message;
    overlay_queue_hud_text(lines, MESSAGE_ROW_INDEX + 1);
}


// `screenshot_note_frame` runs once per shown frame, in menus too. It saves the frame that
// follows a press of the screenshot key. While the save is pending, it queues no message, and
// the core queues no HUD text; the saved frame would show that text otherwise.
void screenshot_note_frame(void *context) {
    if (is_save_pending) {
        save_screenshot(context);
        is_save_pending = false;
    } else if (is_screenshot_key_pressed()) {
        is_save_pending = true;
    }
    if (!is_save_pending)
        queue_message();
}


// `screenshot_is_pending` tells whether the next shown frame is saved as a screenshot.
bool screenshot_is_pending(void) {
    return is_save_pending;
}
