#include "UsbCameraDiscovery.h"

#include <opencv2/videoio.hpp>
#ifdef Q_OS_WIN
#include <QLibrary>
#include <windows.h>
#include <dshow.h>
#include <mfapi.h>
#include <mfidl.h>
#endif

namespace UsbCameraDiscovery {
#ifdef Q_OS_WIN
namespace {
QList<Endpoint> directShowVideoInputs()
{
    QList<Endpoint> devices;
    const HRESULT initializeResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool uninitialize = initializeResult == S_OK || initializeResult == S_FALSE;
    if (FAILED(initializeResult) && initializeResult != RPC_E_CHANGED_MODE)
        return devices;

    ICreateDevEnum* deviceEnumerator = nullptr;
    IEnumMoniker* monikerEnumerator = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_SystemDeviceEnum, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_ICreateDevEnum,
                                   reinterpret_cast<void**>(&deviceEnumerator))) &&
        deviceEnumerator &&
        deviceEnumerator->CreateClassEnumerator(CLSID_VideoInputDeviceCategory,
                                                &monikerEnumerator, 0) == S_OK &&
        monikerEnumerator) {
        IMoniker* moniker = nullptr;
        while (monikerEnumerator->Next(1, &moniker, nullptr) == S_OK) {
            Endpoint info;
            IPropertyBag* properties = nullptr;
            if (SUCCEEDED(moniker->BindToStorage(nullptr, nullptr, IID_IPropertyBag,
                                                 reinterpret_cast<void**>(&properties))) &&
                properties) {
                auto readString = [properties](const wchar_t* key) {
                    VARIANT value; VariantInit(&value);
                    QString result;
                    if (SUCCEEDED(properties->Read(key, &value, nullptr)) && value.vt == VT_BSTR)
                        result = QString::fromWCharArray(value.bstrVal).trimmed();
                    VariantClear(&value);
                    return result;
                };
                info.name = readString(L"FriendlyName");
                info.nativeId = readString(L"DevicePath");
                properties->Release();
            }
            if (info.nativeId.isEmpty()) {
                IBindCtx* context = nullptr;
                LPOLESTR displayName = nullptr;
                if (SUCCEEDED(CreateBindCtx(0, &context)) && context) {
                    if (SUCCEEDED(moniker->GetDisplayName(context, nullptr, &displayName)) && displayName) {
                        info.nativeId = QString::fromWCharArray(displayName);
                        CoTaskMemFree(displayName);
                    }
                    context->Release();
                }
            }
            info.index = devices.size();
            devices.append(info);
            moniker->Release();
        }
    }
    if (monikerEnumerator) monikerEnumerator->Release();
    if (deviceEnumerator) deviceEnumerator->Release();
    if (uninitialize) CoUninitialize();
    return devices;
}

QList<Endpoint> mediaFoundationVideoInputs()
{
    QList<Endpoint> devices;
    // Load at runtime: Windows editions without Media Foundation can still
    // start Delta X and use any supported DirectShow devices.
    QLibrary media(QStringLiteral("mf"));
    QLibrary platform(QStringLiteral("mfplat"));
    const auto startup = reinterpret_cast<decltype(&MFStartup)>(platform.resolve("MFStartup"));
    const auto shutdown = reinterpret_cast<decltype(&MFShutdown)>(platform.resolve("MFShutdown"));
    const auto create = reinterpret_cast<decltype(&MFCreateAttributes)>(platform.resolve("MFCreateAttributes"));
    const auto enumerateSources = reinterpret_cast<decltype(&MFEnumDeviceSources)>(media.resolve("MFEnumDeviceSources"));
    if (!startup || !shutdown || !create || !enumerateSources)
        return devices;
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(com) && com != RPC_E_CHANGED_MODE)
        return devices;
    if (SUCCEEDED(startup(MF_VERSION, MFSTARTUP_LITE))) {
        IMFAttributes* attributes = nullptr;
        IMFActivate** sources = nullptr;
        UINT32 count = 0;
        if (SUCCEEDED(create(&attributes, 1)) &&
            SUCCEEDED(attributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                                          MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID)) &&
            SUCCEEDED(enumerateSources(attributes, &sources, &count))) {
            for (UINT32 i = 0; i < count; ++i) {
                auto read = [source=sources[i]](REFGUID key) {
                    wchar_t* text = nullptr;
                    UINT32 length = 0;
                    QString result;
                    if (SUCCEEDED(source->GetAllocatedString(key, &text, &length)) && text)
                        result = QString::fromWCharArray(text,length);
                    CoTaskMemFree(text);
                    return result;
                };
                devices.append({int(i), read(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME),
                                read(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK)});
                sources[i]->Release();
            }
        }
        CoTaskMemFree(sources);
        if (attributes) attributes->Release();
        shutdown();
    }
    if (SUCCEEDED(com)) CoUninitialize();
    return devices;
}
} // namespace
#endif

QList<Endpoint> enumerate(int backend)
{
#ifdef Q_OS_WIN
    if (backend == cv::CAP_MSMF) return mediaFoundationVideoInputs();
    if (backend == cv::CAP_DSHOW) return directShowVideoInputs();
#else
    Q_UNUSED(backend)
#endif
    return {};
}
} // namespace UsbCameraDiscovery
