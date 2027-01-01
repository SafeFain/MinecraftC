#include "platform/native/WindowsUrl.h"

#if defined(MINECRAFTC_WINDOWS_URI_LAUNCHER)
#include "debug/Log.h"

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.System.h>

bool Platform::tryLaunchUri(const std::string& url) {
    using namespace winrt::Windows;
    Foundation::IAsyncOperation<bool> launch{nullptr};
    try {
        // SDL's Windows ShellExecute path can report success without opening a tab.
        launch = System::Launcher::LaunchUriAsync(Foundation::Uri(winrt::to_hstring(url)));
        // Never block the window thread or retain the menu while the handler starts.
        launch.Completed([url](const auto& operation, Foundation::AsyncStatus status) {
            if (status != Foundation::AsyncStatus::Completed || !operation.GetResults())
                LOG_WARN("Windows could not open URL '" << url << "'");
        });
    } catch (const winrt::hresult_error& error) {
        LOG_WARN("Windows URI launcher: " << winrt::to_string(error.message()));
    }
    return launch != nullptr;
}
#endif
