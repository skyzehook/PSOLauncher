#pragma once

#include <mfplay.h>

#include <atomic>

class LauncherMedia
{
    class Events final : public IMFPMediaPlayerCallback
    {
        std::atomic<ULONG> refs{1};
        bool rewinding = false;
        const bool silent;
        const bool* const enabled;

      public:
        Events(bool mute, const bool* playEnabled) : silent(mute), enabled(playEnabled)
        {
        }
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** result) override
        {
            if (!result) return E_POINTER;
            *result = nullptr;
            if (id != __uuidof(IUnknown) && id != __uuidof(IMFPMediaPlayerCallback)) return E_NOINTERFACE;
            *result = static_cast<IMFPMediaPlayerCallback*>(this);
            AddRef();
            return S_OK;
        }
        ULONG STDMETHODCALLTYPE AddRef() override
        {
            return ++refs;
        }
        ULONG STDMETHODCALLTYPE Release() override
        {
            const ULONG count = --refs;
            if (!count) delete this;
            return count;
        }
        void STDMETHODCALLTYPE OnMediaPlayerEvent(MFP_EVENT_HEADER* event) override
        {
            if (FAILED(event->hrEvent)) return;
            if (event->eEventType == MFP_EVENT_TYPE_MEDIAITEM_SET)
            {
                if (silent) event->pMediaPlayer->SetMute(TRUE);
                if (!enabled || *enabled) event->pMediaPlayer->Play();
            }
            else if (event->eEventType == MFP_EVENT_TYPE_PLAYBACK_ENDED)
            {
                PROPVARIANT beginning{};
                beginning.vt = VT_I8;
                constexpr GUID positionIn100ns{};
                rewinding = SUCCEEDED(event->pMediaPlayer->SetPosition(positionIn100ns, &beginning));
            }
            else if (event->eEventType == MFP_EVENT_TYPE_POSITION_SET && rewinding)
            {
                rewinding = false;
                if (!enabled || *enabled) event->pMediaPlayer->Play();
            }
        }
    };

    IMFPMediaPlayer* video = nullptr;
    IMFPMediaPlayer* music = nullptr;
    bool musicEnabled = false;
    std::filesystem::path videoPath, musicPath;

    static bool StartPlayer(HWND surface, int id, const wchar_t* extension, std::filesystem::path& mediaPath, IMFPMediaPlayer*& player, const bool* enabled = nullptr)
    {
        static const HMODULE mediaLibrary =
            LoadLibraryExW(L"mfplay.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!mediaLibrary) return false;
        const auto create = reinterpret_cast<decltype(&MFPCreateMediaPlayer)>(GetProcAddress(mediaLibrary, "MFPCreateMediaPlayer"));
        if (!create) return false;

        const HMODULE module = GetModuleHandleW(nullptr);
        const HRSRC resource = FindResourceW(module, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10));
        if (!resource) return false;
        const LPVOID data = LockResource(LoadResource(module, resource));
        const DWORD size = SizeofResource(module, resource);
        if (!data || !size) return false;

        wchar_t folder[MAX_PATH]{}, file[MAX_PATH]{};
        const DWORD length = GetTempPathW(MAX_PATH, folder);
        if (!length || length >= MAX_PATH || !GetTempFileNameW(folder, L"PSO", 0, file)) return false;
        mediaPath = file;
        auto typedPath = mediaPath;
        typedPath += extension;
        if (!MoveFileW(mediaPath.c_str(), typedPath.c_str())) return false;
        mediaPath = std::move(typedPath);
        std::ofstream stream(mediaPath, std::ios::binary | std::ios::trunc);
        stream.write(static_cast<const char*>(data), size);
        stream.close();
        if (!stream) return false;

        auto* callback = new Events(surface != nullptr, enabled);
        const HRESULT result = create(mediaPath.c_str(), FALSE, MFP_OPTION_NONE, callback, surface, &player);
        callback->Release();
        return SUCCEEDED(result);
    }

    static void StopPlayer(IMFPMediaPlayer*& player, std::filesystem::path& mediaPath)
    {
        if (player)
        {
            player->Shutdown();
            player->Release();
            player = nullptr;
        }
        if (!mediaPath.empty())
        {
            DeleteFileW(mediaPath.c_str());
            mediaPath.clear();
        }
    }

  public:
    bool StartVideo(HWND surface)
    {
        return StartPlayer(surface, 201, L".mp4", videoPath, video);
    }

    bool DrawVideo() const
    {
        return video && SUCCEEDED(video->UpdateVideo());
    }

    bool Music(bool enabled)
    {
        musicEnabled = enabled;
        if (music)
        {
            if (enabled)
                music->Play();
            else
                music->Pause();
            return true;
        }
        if (!enabled) return true;
        if (StartPlayer(nullptr, 202, L".wav", musicPath, music, &musicEnabled)) return true;
        musicEnabled = false;
        StopPlayer(music, musicPath);
        return false;
    }
    void Stop()
    {
        StopPlayer(music, musicPath);
        StopPlayer(video, videoPath);
    }
};