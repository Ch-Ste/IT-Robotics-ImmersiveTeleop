// Windows only (WASAPI). Lists the capture devices, then plays the chosen microphone on the
// default speakers so you can check the camera microphones. Build: g++ audio_loopback_test_win.cpp -lole32 -loleaut32
// Not built by CMake, not tested after the repo cleanup.
#include <iostream>
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")

int main() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    IMMDeviceEnumerator* pEnum = nullptr;
    IMMDeviceCollection* pCol  = nullptr;

    CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr,
        CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&pEnum);

    // --- LIST ALL MIC DEVICES ---
    pEnum->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &pCol);
    UINT count = 0;
    pCol->GetCount(&count);

    std::cout << "=== CAPTURE DEVICES FOUND: " << count << " ===" << std::endl;
    for (UINT i = 0; i < count; i++) {
        IMMDevice* pDev = nullptr;
        pCol->Item(i, &pDev);
        IPropertyStore* pStore = nullptr;
        pDev->OpenPropertyStore(STGM_READ, &pStore);
        PROPVARIANT name;
        PropVariantInit(&name);
        pStore->GetValue(PKEY_Device_FriendlyName, &name);
        std::wcout << L"  [" << i << L"] " << name.pwszVal << std::endl;
        PropVariantClear(&name);
        pStore->Release();
        pDev->Release();
    }

    // --- SELECT DEVICE ---
    UINT chosen = 0;
    std::cout << "\nEnter device index to test: ";
    std::cin >> chosen;

    IMMDevice* pCaptureDev = nullptr;
    pCol->Item(chosen, &pCaptureDev);

    // --- SETUP CAPTURE ---
    IAudioClient*        pCaptureClient = nullptr;
    IAudioCaptureClient* pCaptureCC     = nullptr;

    pCaptureDev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&pCaptureClient);

    WAVEFORMATEX* pwfx = nullptr;
    pCaptureClient->GetMixFormat(&pwfx);

    std::cout << "\nAudio Format:"
              << "\n  Channels:    " << pwfx->nChannels
              << "\n  Sample Rate: " << pwfx->nSamplesPerSec
              << "\n  Bit Depth:   " << pwfx->wBitsPerSample
              << std::endl;

    pCaptureClient->Initialize(AUDCLNT_SHAREMODE_SHARED, 0,
        10000000, 0, pwfx, nullptr);
    pCaptureClient->GetService(__uuidof(IAudioCaptureClient), (void**)&pCaptureCC);

    // --- SETUP PLAYBACK (default speakers) ---
    IMMDevice*        pPlayDev    = nullptr;
    IAudioClient*     pPlayClient = nullptr;
    IAudioRenderClient* pRender   = nullptr;

    pEnum->GetDefaultAudioEndpoint(eRender, eConsole, &pPlayDev);
    pPlayDev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&pPlayClient);
    pPlayClient->Initialize(AUDCLNT_SHAREMODE_SHARED, 0,
        10000000, 0, pwfx, nullptr);  // Same format as capture
    pPlayClient->GetService(__uuidof(IAudioRenderClient), (void**)&pRender);

    // --- START ---
    pCaptureClient->Start();
    pPlayClient->Start();

    std::cout << "\n*** Mic is LIVE — you should hear yourself ***" << std::endl;
    std::cout << "Press ENTER to stop..." << std::endl;

    // Run capture+playback loop in background
    bool running = true;
    std::thread audio_loop([&]() {
        while (running) {
            Sleep(10);

            UINT32 packetSize = 0;
            pCaptureCC->GetNextPacketSize(&packetSize);

            while (packetSize > 0) {
                BYTE*  pData     = nullptr;
                UINT32 numFrames = 0;
                DWORD  flags     = 0;

                pCaptureCC->GetBuffer(&pData, &numFrames, &flags, nullptr, nullptr);

                // Write to playback buffer
                UINT32 padding = 0;
                pPlayClient->GetCurrentPadding(&padding);
                UINT32 bufferSize = 0;
                pPlayClient->GetBufferSize(&bufferSize);
                UINT32 available = bufferSize - padding;

                if (numFrames <= available) {
                    BYTE* pPlayData = nullptr;
                    pRender->GetBuffer(numFrames, &pPlayData);
                    if (flags & AUDCLNT_BUFFERFLAGS_SILENT) {
                        memset(pPlayData, 0, numFrames * pwfx->nBlockAlign);
                    } else {
                        memcpy(pPlayData, pData, numFrames * pwfx->nBlockAlign);
                    }
                    pRender->ReleaseBuffer(numFrames, 0);
                }

                pCaptureCC->ReleaseBuffer(numFrames);
                pCaptureCC->GetNextPacketSize(&packetSize);
            }
        }
    });

    std::cin.ignore();
    std::cin.get();  // Wait for ENTER
    running = false;
    audio_loop.join();

    // --- CLEANUP ---
    pCaptureClient->Stop();
    pPlayClient->Stop();
    CoTaskMemFree(pwfx);
    pCaptureCC->Release();  pCaptureClient->Release();  pCaptureDev->Release();
    pRender->Release();     pPlayClient->Release();     pPlayDev->Release();
    pCol->Release();        pEnum->Release();
    CoUninitialize();

    std::cout << "Stopped." << std::endl;
    return 0;
}