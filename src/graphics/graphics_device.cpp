#include "graphics_device.hpp"

#include <cwchar>
#include <iterator>

#include "resource_ids.hpp"

namespace segah {

GraphicsDevice::~GraphicsDevice() {
    Shutdown();
}

bool GraphicsDevice::Initialize(HINSTANCE instance) {
    return InitGraphics3D() && InitDirect2D() && InitComposition() && InitText(instance);
}

void GraphicsDevice::Shutdown() {
    fontCollection_.Reset();
    dwriteFactory_.Reset();
    familyName_.clear();
    if (!tempFontPath_.empty()) {
        DeleteFileW(tempFontPath_.c_str());
        tempFontPath_.clear();
    }
    compDevice_.Reset();
    d2dDevice_.Reset();
    d2dFactory_.Reset();
    dxgiDevice_.Reset();
    d3dDevice_.Reset();
}

bool GraphicsDevice::InitGraphics3D() {
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0};
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> immediate;
    HRESULT result = D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
        static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION,
        d3dDevice_.ReleaseAndGetAddressOf(), nullptr, immediate.ReleaseAndGetAddressOf());
    if (FAILED(result)) {
        result = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
            static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION,
            d3dDevice_.ReleaseAndGetAddressOf(), nullptr, immediate.ReleaseAndGetAddressOf());
    }
    return SUCCEEDED(result) && SUCCEEDED(d3dDevice_.As(&dxgiDevice_));
}

bool GraphicsDevice::InitDirect2D() {
    D2D1_FACTORY_OPTIONS const factoryOptions{};
    HRESULT const result = D2D1CreateFactory(
        D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &factoryOptions,
        reinterpret_cast<void**>(d2dFactory_.ReleaseAndGetAddressOf()));
    return SUCCEEDED(result) && SUCCEEDED(d2dFactory_->CreateDevice(
                                    dxgiDevice_.Get(), d2dDevice_.ReleaseAndGetAddressOf()));
}

bool GraphicsDevice::InitComposition() {
    return SUCCEEDED(
        DCompositionCreateDevice(dxgiDevice_.Get(), __uuidof(IDCompositionDevice),
                                 reinterpret_cast<void**>(compDevice_.ReleaseAndGetAddressOf())));
}

bool GraphicsDevice::InitText(HINSTANCE instance) {
    HRESULT const result =
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory5),
                            reinterpret_cast<IUnknown**>(dwriteFactory_.ReleaseAndGetAddressOf()));
    if (FAILED(result)) {
        return false;
    }

    HRSRC resource = FindResourceW(instance, MAKEINTRESOURCEW(IDR_VAZIRMATN), RT_RCDATA);
    if (resource == nullptr) {
        return true;
    }
    HGLOBAL loaded = LoadResource(instance, resource);
    if (loaded == nullptr) {
        return true;
    }
    const void* data = LockResource(loaded);
    const DWORD size = SizeofResource(instance, resource);
    if (data == nullptr || size == 0) {
        return true;
    }

    // DirectWrite reads font files from disk, so the embedded resource is
    // unpacked to a temporary file once per process and deleted on shutdown.
    wchar_t tempDirectory[MAX_PATH]{};
    const DWORD directoryLength = GetTempPathW(MAX_PATH, tempDirectory);
    if (directoryLength == 0 || directoryLength >= MAX_PATH) {
        return true;
    }
    wchar_t tempFile[MAX_PATH]{};
    if (GetTempFileNameW(tempDirectory, L"seg", 0, tempFile) == 0) {
        return true;
    }
    HANDLE file = CreateFileW(tempFile, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_TEMPORARY, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        DeleteFileW(tempFile);
        return true;
    }
    DWORD written = 0;
    const BOOL writeOk = WriteFile(file, data, size, &written, nullptr);
    CloseHandle(file);
    if ((writeOk == 0) || written != size) {
        DeleteFileW(tempFile);
        return true;
    }
    tempFontPath_ = tempFile;

    Microsoft::WRL::ComPtr<IDWriteFontFile> fontFile;
    if (FAILED(dwriteFactory_->CreateFontFileReference(tempFontPath_.c_str(), nullptr,
                                                       fontFile.ReleaseAndGetAddressOf()))) {
        return true;
    }
    Microsoft::WRL::ComPtr<IDWriteFontSetBuilder> setBuilderBase;
    if (FAILED(dwriteFactory_->CreateFontSetBuilder(setBuilderBase.ReleaseAndGetAddressOf()))) {
        return true;
    }
    Microsoft::WRL::ComPtr<IDWriteFontSetBuilder1> setBuilder;
    if (FAILED(setBuilderBase.As(&setBuilder))) {
        return true;
    }
    if (FAILED(setBuilder->AddFontFile(fontFile.Get()))) {
        Microsoft::WRL::ComPtr<IDWriteFontFaceReference> faceReference;
        if (FAILED(dwriteFactory_->CreateFontFaceReference(
                fontFile.Get(), 0, DWRITE_FONT_SIMULATIONS_NONE,
                faceReference.ReleaseAndGetAddressOf())) ||
            FAILED(setBuilder->AddFontFaceReference(faceReference.Get()))) {
            return true;
        }
    }
    Microsoft::WRL::ComPtr<IDWriteFontSet> fontSet;
    if (FAILED(setBuilder->CreateFontSet(fontSet.ReleaseAndGetAddressOf()))) {
        return true;
    }
    dwriteFactory_->CreateFontCollectionFromFontSet(fontSet.Get(),
                                                    fontCollection_.ReleaseAndGetAddressOf());

    // Take the family name from the embedded file instead of assuming one, so
    // another Vazirmatn cut ("Vazirmatn UI", ...) keeps working when swapped in.
    Microsoft::WRL::ComPtr<IDWriteFontFamily> family;
    Microsoft::WRL::ComPtr<IDWriteLocalizedStrings> familyNames;
    if (fontCollection_ != nullptr &&
        SUCCEEDED(fontCollection_->GetFontFamily(0, family.ReleaseAndGetAddressOf())) &&
        family != nullptr &&
        SUCCEEDED(family->GetFamilyNames(familyNames.ReleaseAndGetAddressOf())) &&
        familyNames != nullptr) {
        wchar_t name[128]{};
        if (SUCCEEDED(familyNames->GetString(0, name, static_cast<UINT32>(std::size(name))))) {
            familyName_ = name;
        }
    }
    return true;
}

Microsoft::WRL::ComPtr<IDWriteTextFormat> GraphicsDevice::CreateTextFormat(
    float size, DWRITE_TEXT_ALIGNMENT alignment, DWRITE_READING_DIRECTION direction,
    DWRITE_WORD_WRAPPING wrapping, DWRITE_PARAGRAPH_ALIGNMENT paragraph,
    DWRITE_FONT_WEIGHT weight) {
    Microsoft::WRL::ComPtr<IDWriteTextFormat> format;
    if (dwriteFactory_ == nullptr) {
        return format;
    }
    HRESULT result = E_FAIL;
    if (fontCollection_ != nullptr) {
        const wchar_t* familyName = familyName_.empty() ? L"Vazirmatn" : familyName_.c_str();
        result = dwriteFactory_->CreateTextFormat(
            familyName, fontCollection_.Get(), weight, DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL, size, L"fa-IR", format.ReleaseAndGetAddressOf());
    }
    if (FAILED(result)) {
        result = dwriteFactory_->CreateTextFormat(
            L"Segoe UI", nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL, size, L"fa-IR", format.ReleaseAndGetAddressOf());
    }
    if (FAILED(result) || format == nullptr) {
        return format;
    }
    format->SetTextAlignment(alignment);
    format->SetParagraphAlignment(paragraph);
    format->SetReadingDirection(direction);
    format->SetWordWrapping(wrapping);
    return format;
}

}  // namespace segah
