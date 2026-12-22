// F12 saves a screenshot: the next frame after the key press, as a BMP file in the
// `screenshots` folder of the game. After the save, a HUD line shows the file path for 3
// seconds. The screenshots have no setting. The mod queues its HUD text in each frame for the
// next one, and queues none in the frame of the key press, so that the saved frame has no mod
// HUD text.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>
#include <tuple>
#include <windows.h>
#include <ddraw.h>

#include "mod.h"
#include "interface.h"
#include "overlay.h"
#include "keyboard.h"
#include "gc_screen.h"

using namespace std;

namespace {

constexpr const char *folderName = "screenshots";
constexpr int maxNameNumber = 100;            // last `_N` suffix for files of the same second
constexpr int bitmapFileType = 0x4d42;        // "BM" as a little-endian 16-bit value
constexpr int rowAlignment = 4;               // BMP rows start on 4-byte boundaries
constexpr int bytesPerPixel = 3;              // 24-bit color, blue, green, red
constexpr int timeTextBytes = 32;
constexpr int suffixTextBytes = 16;
constexpr int messageRowIndex = 4;                 // HUD row below the status and key lines
constexpr int messageDurationMs = 3000;            // display time of the "saved" message
constexpr int messageBytes = MAX_PATH + 32;        // path plus the message text around it

// "Saved" message that the HUD shows after a screenshot.
struct SavedMessage_ {
    char text[messageBytes] = {};
    uint64_t endMs = 0;        // `GetTickCount64()` tick count when the message disappears
};

constinit SavedMessage_ SavedMessage;

constinit bool WasKeyDown = false;
constinit bool IsSavePending = false;        // the next shown frame will be saved as a screenshot


// `isScreenshotKeyPressed` returns true once per press of the screenshot key, tracked by
// `wasDown`, and only while the game window is in front.
bool isScreenshotKeyPressed(bool &wasDown) {
    if (!keyboard::isNewPress(shot::key, wasDown))
        return false;

    // Otherwise, F12 in another program would take a screenshot too.
    DWORD processId = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &processId);
    bool isGameInFront = processId == GetCurrentProcessId();
    return isGameInFront;
}


// `copyFrame` copies the render buffer of the D3DX `context` into a 24-bit GDI bitmap, at any
// screen color depth, and returns its header, the bitmap that the caller deletes, and the pixels
// of the bitmap (bottom-up rows padded to `rowAlignment` bytes). On failure, it logs and returns
// a null bitmap.
[[nodiscard]] tuple<BITMAPINFOHEADER, HBITMAP, const BYTE *> copyFrame(void *context) {
    IDirectDrawSurface7 *Surface = gc::readPointer(context, gc::contextRenderBuffer);
    if (!Surface) {
        mod::writeLog("screenshot: failed: no render buffer");
        return {};
    }
    DDSURFACEDESC2 Description = {};
    Description.dwSize = sizeof Description;
    HRESULT result = Surface->GetSurfaceDesc(&Description);
    if (FAILED(result)) {
        mod::writeLog("screenshot: failed: no size of the render buffer (0x%08lx)",
                      static_cast<unsigned long>(result));
        return {};
    }

    // `GetDC` locks the render buffer until `ReleaseDC`, which every path below calls.
    HDC renderDeviceContext = nullptr;
    if (FAILED(Surface->GetDC(&renderDeviceContext))) {
        mod::writeLog("screenshot: failed: no device context of the render buffer");
        return {};
    }

    // A positive height gives bottom-up rows, the row order of BMP files.
    int width = static_cast<int>(Description.dwWidth);
    int height = static_cast<int>(Description.dwHeight);
    int pixelByteCount = width * bytesPerPixel;
    int rowByteCount = (pixelByteCount + rowAlignment - 1) / rowAlignment * rowAlignment;
    BITMAPINFO Info = {};
    Info.bmiHeader = BITMAPINFOHEADER{
        .biSize = sizeof(BITMAPINFOHEADER),
        .biWidth = width,
        .biHeight = height,
        .biPlanes = 1,
        .biBitCount = bytesPerPixel * 8,
        .biCompression = BI_RGB,
        .biSizeImage = static_cast<DWORD>(rowByteCount * height),
        .biXPelsPerMeter = 0,
        .biYPelsPerMeter = 0,
        .biClrUsed = 0,
        .biClrImportant = 0,
    };

    // A DIB section (a bitmap in process memory) lets the file write read the copied pixels.
    void *pixels = nullptr;
    HBITMAP bitmap =
        CreateDIBSection(renderDeviceContext, &Info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    HDC memoryDeviceContext = CreateCompatibleDC(renderDeviceContext);
    bool isCopied = false;
    if (bitmap && memoryDeviceContext) {
        HGDIOBJ defaultBitmap = SelectObject(memoryDeviceContext, bitmap);
        isCopied = BitBlt(memoryDeviceContext, 0, 0, width, height, renderDeviceContext, 0, 0,
                          SRCCOPY) != 0;
        SelectObject(memoryDeviceContext, defaultBitmap);
    }
    if (memoryDeviceContext)
        DeleteDC(memoryDeviceContext);
    Surface->ReleaseDC(renderDeviceContext);

    // GDI can batch its drawing. Without the flush, the bitmap memory could still miss the copy.
    GdiFlush();
    if (!isCopied) {
        mod::writeLog("screenshot: failed: the frame could not be copied (%dx%d)", width, height);
        if (bitmap)
            DeleteObject(bitmap);
        return {};
    }
    auto copiedPixels = static_cast<const BYTE *>(pixels);
    return {Info.bmiHeader, bitmap, copiedPixels};
}


// `createScreenshotFile` creates a file such as `screenshots\gc_2026-01-31_18-05-09.bmp`,
// with suffixes `_2` to `_100` for later shots in the same second, and returns it open for
// writing, with its path. On failure, it logs why and returns `INVALID_HANDLE_VALUE`.
[[nodiscard]] tuple<HANDLE, array<char, MAX_PATH>> createScreenshotFile() {
    // A path cut to `MAX_PATH` would name another folder or file.
    array<char, MAX_PATH> path = {};
    char folderPath[MAX_PATH];
    int folderLength =
        snprintf(folderPath, sizeof folderPath, "%s%s", mod::getGameFolderPath(), folderName);
    if (folderLength >= ssize(folderPath)) {
        mod::writeLog("screenshot: failed: the game folder path is too long");
        return {INVALID_HANDLE_VALUE, path};
    }
    // A failure for an existing folder is harmless; other failures make `CreateFileA` fail.
    CreateDirectoryA(folderPath, nullptr);

    SYSTEMTIME Now;
    GetLocalTime(&Now);
    char timeText[timeTextBytes];
    snprintf(timeText, sizeof timeText, "%04d-%02d-%02d_%02d-%02d-%02d", Now.wYear, Now.wMonth,
             Now.wDay, Now.wHour, Now.wMinute, Now.wSecond);

    // Only an existing name moves on to the next suffix. Any other error ends the search.
    for (int number = 1; number <= maxNameNumber; number++) {
        char suffixText[suffixTextBytes] = "";
        if (number > 1)
            snprintf(suffixText, sizeof suffixText, "_%d", number);
        int pathLength = snprintf(path.data(), path.size(), "%s\\gc_%s%s.bmp", folderPath,
                                  timeText, suffixText);
        if (pathLength >= ssize(path)) {
            mod::writeLog("screenshot: failed: the file path in %s is too long", folderPath);
            return {INVALID_HANDLE_VALUE, path};
        }
        HANDLE file = CreateFileA(path.data(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE)
            return {file, path};
        if (GetLastError() != ERROR_FILE_EXISTS)
            break;
    }
    mod::writeLog("screenshot: failed: cannot create a file in %s (error %lu)", folderPath,
                  GetLastError());
    return {INVALID_HANDLE_VALUE, path};
}


// `writeBytes` writes `data` and returns true only when all of it was written. It logs the
// reason for a failed or short write.
[[nodiscard]] bool writeBytes(HANDLE file, span<const std::byte> data) {
    DWORD writtenSize = 0;
    int size = ssize(data);
    BOOL hasSucceeded =
        WriteFile(file, data.data(), static_cast<DWORD>(size), &writtenSize, nullptr);
    if (hasSucceeded == 0) {
        mod::writeLog("screenshot: write failed (error %lu)", GetLastError());
        return false;
    }
    bool isWritten = static_cast<int>(writtenSize) == size;
    if (!isWritten)
        mod::writeLog("screenshot: wrote %lu of %d bytes", writtenSize, size);
    return isWritten;
}


// `writeBitmapFile` writes a BMP file: file header, the bitmap `Header`, then the pixel rows
// exactly as GDI stored them. It returns true when the whole file was written.
[[nodiscard]] bool writeBitmapFile(HANDLE file,
                                   const BITMAPINFOHEADER &Header,
                                   const BYTE *pixels) {

    int offset = sizeof(BITMAPFILEHEADER) + sizeof Header;
    BITMAPFILEHEADER FileHeader = {
        .bfType = bitmapFileType,
        .bfSize = static_cast<DWORD>(offset) + Header.biSizeImage,
        .bfReserved1 = 0,
        .bfReserved2 = 0,
        .bfOffBits = static_cast<DWORD>(offset),
    };

    span<const std::byte> fileHeaderBytes = as_bytes(span(&FileHeader, 1));
    span<const std::byte> infoHeaderBytes = as_bytes(span(&Header, 1));
    span<const std::byte> pixelBytes = as_bytes(span(pixels, Header.biSizeImage));
    bool isWritten = writeBytes(file, fileHeaderBytes);
    isWritten = isWritten && writeBytes(file, infoHeaderBytes);
    isWritten = isWritten && writeBytes(file, pixelBytes);
    return isWritten;
}


// `saveScreenshot` saves the current frame to a new file and sets the `SavedMessage` that shows
// its path. It logs the path, or the reason for a failure.
void saveScreenshot(void *context, SavedMessage_ &SavedMessage) {
    auto [Header, bitmap, pixels] = copyFrame(context);
    if (!bitmap)
        return;

    // `createScreenshotFile` and the writes of `writeBitmapFile` log the reason for a failure.
    auto [file, path] = createScreenshotFile();
    bool isCreated = file != INVALID_HANDLE_VALUE;
    bool isWritten = isCreated && writeBitmapFile(file, Header, pixels);
    if (isCreated)
        CloseHandle(file);
    DeleteObject(bitmap);

    if (isCreated && !isWritten) {
        // A partly written file would remain as a broken screenshot.
        mod::writeLog("screenshot: failed: cannot write %s", path.data());
        DeleteFileA(path.data());
    } else if (isWritten) {
        mod::writeLog("screenshot: %s (%ldx%ld)", path.data(), Header.biWidth, Header.biHeight);

        // The HUD cuts a message longer than its row limit; the whole path is written to the log.
        snprintf(SavedMessage.text, sizeof SavedMessage.text, "Screenshot saved to %s",
                 path.data());
        SavedMessage.endMs = GetTickCount64() + messageDurationMs;
    }
}


// `queueMessage` queues the `SavedMessage` for the HUD until its display time has passed.
void queueMessage(const SavedMessage_ &SavedMessage) {
    if (GetTickCount64() >= SavedMessage.endMs)
        return;

    // Empty lines place the message on its row without replacing the status and key rows.
    const char *lines[messageRowIndex + 1];
    fill_n(lines, messageRowIndex, "");
    lines[messageRowIndex] = SavedMessage.text;
    overlay::queueHudText(lines);
}

}        // --------------------- END namespace ---------------------


// `shot::noteFrame` saves the shown frame (menus too) that follows a screenshot key press. While
// the save is pending, it and the core queue no HUD text, which the saved frame would show.
bool shot::noteFrame(void *context) {
    if (IsSavePending) {
        saveScreenshot(context, SavedMessage);
        IsSavePending = false;
    } else if (isScreenshotKeyPressed(WasKeyDown)) {
        IsSavePending = true;
    }
    if (!IsSavePending)
        queueMessage(SavedMessage);
    return IsSavePending;
}
