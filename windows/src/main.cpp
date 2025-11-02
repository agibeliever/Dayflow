// Minimal Windows recorder prototype for Dayflow on Windows.
// Captures the primary display at 1 FPS and writes PNG frames into
// %LOCALAPPDATA%/DayflowWin/<YYYY-MM-DD>/<HHMMSS>/ directories.
//
// This mirrors the macOS recorder's behaviour closely enough to plug into the
// existing AI summarisation pipeline. Swap the GDI+ capture code with the
// Desktop Duplication API and add WASAPI loopback + Media Foundation muxing
// as you iterate towards feature parity.

#include <windows.h>
#include <shlobj.h>
#include <gdiplus.h>

#include <chrono>
#include <cstdlib>
#include <cwchar>
#include <filesystem>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <system_error>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using namespace Gdiplus;

namespace {

using namespace std::chrono_literals;

constexpr auto kFrameInterval = 1s;
constexpr int kFramesPerSegment = 15;
constexpr auto kMaxSegmentAge = 72h;

class ComApartment {
public:
    ComApartment() {
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) {
            throw std::runtime_error("Failed to initialise COM apartment");
        }
        shouldUninitialize_ = SUCCEEDED(hr);
    }

    ComApartment(const ComApartment&) = delete;
    ComApartment& operator=(const ComApartment&) = delete;

    ~ComApartment() {
        if (shouldUninitialize_) {
            CoUninitialize();
        }
    }

private:
    bool shouldUninitialize_ = false;
};

class GdiplusScope {
public:
    GdiplusScope() {
        GdiplusStartupInput input = {};
        input.GdiplusVersion = 1;
        if (GdiplusStartup(&token_, &input, nullptr) != Ok) {
            throw std::runtime_error("Failed to start GDI+");
        }
    }

    GdiplusScope(const GdiplusScope&) = delete;
    GdiplusScope& operator=(const GdiplusScope&) = delete;

    ~GdiplusScope() {
        if (token_ != 0) {
            GdiplusShutdown(token_);
        }
    }

private:
    ULONG_PTR token_ = 0;
};

std::optional<CLSID> FindEncoderClsid(const WCHAR* format) {
    UINT num = 0;
    UINT size = 0;
    if (GetImageEncodersSize(&num, &size) != Ok || size == 0) {
        return std::nullopt;
    }

    std::vector<BYTE> buffer(size);
    auto* codecs = reinterpret_cast<ImageCodecInfo*>(buffer.data());
    if (GetImageEncoders(num, size, codecs) != Ok) {
        return std::nullopt;
    }

    for (UINT j = 0; j < num; ++j) {
        if (wcscmp(codecs[j].MimeType, format) == 0) {
            return codecs[j].Clsid;
        }
    }

    return std::nullopt;
}

bool SaveScreenPng(const std::wstring& path) {
    const int screenWidth = GetSystemMetrics(SM_CXSCREEN);
    const int screenHeight = GetSystemMetrics(SM_CYSCREEN);

    HDC hScreenDC = GetDC(nullptr);
    if (!hScreenDC) {
        return false;
    }
    HDC hMemoryDC = CreateCompatibleDC(hScreenDC);
    if (!hMemoryDC) {
        ReleaseDC(nullptr, hScreenDC);
        return false;
    }
    HBITMAP hBitmap = CreateCompatibleBitmap(hScreenDC, screenWidth, screenHeight);
    if (!hBitmap) {
        DeleteDC(hMemoryDC);
        ReleaseDC(nullptr, hScreenDC);
        return false;
    }

    HGDIOBJ hOld = SelectObject(hMemoryDC, hBitmap);
    if (hOld == nullptr || hOld == HGDI_ERROR) {
        DeleteObject(hBitmap);
        DeleteDC(hMemoryDC);
        ReleaseDC(nullptr, hScreenDC);
        return false;
    }

    if (!BitBlt(hMemoryDC, 0, 0, screenWidth, screenHeight, hScreenDC, 0, 0, SRCCOPY | CAPTUREBLT)) {
        SelectObject(hMemoryDC, hOld);
        DeleteObject(hBitmap);
        DeleteDC(hMemoryDC);
        ReleaseDC(nullptr, hScreenDC);
        return false;
    }

    SelectObject(hMemoryDC, hOld);
    DeleteDC(hMemoryDC);
    ReleaseDC(nullptr, hScreenDC);

    Bitmap bitmap(hBitmap, nullptr);
    if (bitmap.GetLastStatus() != Ok) {
        DeleteObject(hBitmap);
        return false;
    }

    const auto maybeEncoder = FindEncoderClsid(L"image/png");
    if (!maybeEncoder.has_value()) {
        DeleteObject(hBitmap);
        return false;
    }
    const CLSID pngClsid = maybeEncoder.value();

    Status status = bitmap.Save(path.c_str(), &pngClsid, nullptr);
    DeleteObject(hBitmap);
    return status == Ok;
}

std::wstring GetLocalAppDataPath() {
    PWSTR path = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &path))) {
        throw std::runtime_error("Failed to locate %LOCALAPPDATA%");
    }
    std::wstring result(path);
    CoTaskMemFree(path);
    return result;
}

void CleanupOldSegments(const fs::path& root, const std::chrono::hours maxAge) {
    const auto cutoff = fs::file_time_type::clock::now() -
        std::chrono::duration_cast<fs::file_time_type::duration>(maxAge);
    std::error_code iteratorEc;
    for (const auto& dirEntry : fs::directory_iterator(root, iteratorEc)) {
        if (!dirEntry.is_directory()) {
            continue;
        }
        std::error_code ec;
        const auto lastWrite = fs::last_write_time(dirEntry, ec);
        if (ec) {
            continue;
        }
        if (lastWrite < cutoff) {
            fs::remove_all(dirEntry, ec);
        }
    }

    if (iteratorEc) {
        const std::string message = iteratorEc.message();
        std::wcerr << L"[warn] Unable to iterate DayflowWin root: "
                   << root.c_str();
        if (!message.empty()) {
            std::wcerr << L" (" << std::wstring(message.begin(), message.end()) << L")";
        }
        std::wcerr << std::endl;
    }
}

std::wstring FormatSegmentComponent(int value, int width) {
    wchar_t buffer[16];
    if (swprintf(buffer, width + 1, L"%0*d", width, value) < 0) {
        throw std::runtime_error("Failed to format segment component");
    }
    return {buffer};
}

}  // namespace

int wmain() {
    try {
        const ComApartment apartment;
        GdiplusScope gdiplus;

        const fs::path root = fs::path(GetLocalAppDataPath()) / L"DayflowWin";
        std::error_code dirEc;
        fs::create_directories(root, dirEc);
        if (dirEc) {
            throw std::runtime_error("Failed to create DayflowWin root directory");
        }

        while (true) {
            SYSTEMTIME systemTime;
            GetLocalTime(&systemTime);

            const std::wstring dateComponent = std::to_wstring(systemTime.wYear) + L"-" +
                FormatSegmentComponent(systemTime.wMonth, 2) + L"-" +
                FormatSegmentComponent(systemTime.wDay, 2);
            const std::wstring timeComponent =
                FormatSegmentComponent(systemTime.wHour, 2) +
                FormatSegmentComponent(systemTime.wMinute, 2) +
                FormatSegmentComponent(systemTime.wSecond, 2);

            const fs::path segmentPath = root / dateComponent / timeComponent;
            std::error_code segmentEc;
            fs::create_directories(segmentPath, segmentEc);
            if (segmentEc) {
                std::wcerr << L"[warn] Failed to create segment directory: "
                           << segmentPath.c_str() << std::endl;
                CleanupOldSegments(root, kMaxSegmentAge);
                std::this_thread::sleep_for(kFrameInterval * kFramesPerSegment);
                continue;
            }

            for (int frameIndex = 0; frameIndex < kFramesPerSegment; ++frameIndex) {
                const std::wstring fileName = L"frame_" + FormatSegmentComponent(frameIndex, 4) + L".png";
                const fs::path framePath = segmentPath / fileName;
                if (!SaveScreenPng(framePath.wstring())) {
                    std::wcerr << L"[warn] Failed to capture frame " << fileName << std::endl;
                }
                std::this_thread::sleep_for(kFrameInterval);
            }

            CleanupOldSegments(root, kMaxSegmentAge);
        }
    } catch (const std::exception& ex) {
        std::cerr << "DayflowWin recorder failed: " << ex.what() << std::endl;
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}
