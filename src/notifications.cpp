// Notification Center is a snapshot, not an unread counter. Reread it so replacements,
// dismissals and notifications sent before DockBar started all follow the same rules.
#include "common.h"
#include <windows.foundation.collections.h>
#include <wrl/client.h>
#include <wrl/wrappers/corewrappers.h>

using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Wrappers::HStringReference;
using ABI::Windows::Foundation::IAsyncOperation;
using ABI::Windows::Foundation::Collections::IVectorView;

// MinGW has the WinRT collection and async interfaces, but not the notification headers.
// These are the leading methods, in Windows SDK ABI order, from Windows.ApplicationModel.h,
// windows.ui.notifications.h and windows.ui.notifications.management.h. They must have
// external linkage: Windows supplies the implementations outside this translation unit.
namespace ToastABI {
struct IAppDisplayInfo : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_DisplayName(HSTRING*) = 0;
};
struct IAppInfo : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Id(HSTRING*) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_AppUserModelId(HSTRING*) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_DisplayInfo(IAppDisplayInfo**) = 0;
};
struct IUserNotification : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Notification(IInspectable**) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_AppInfo(IAppInfo**) = 0;
};
using Notifications = IVectorView<IUserNotification*>;
enum class Access : int { Unspecified, Allowed, Denied };
enum class NotificationKinds : unsigned { Toast = 1 };
struct IUserNotificationListener : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE RequestAccessAsync(IAsyncOperation<Access>**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetAccessStatus(Access*) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_NotificationChanged(IUnknown*, EventRegistrationToken*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_NotificationChanged(EventRegistrationToken) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetNotificationsAsync(NotificationKinds, IAsyncOperation<Notifications*>**) = 0;
};
struct IUserNotificationListenerStatics : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Current(IUserNotificationListener**) = 0;
};
constexpr IID listenerStatics = {0xff6123cf, 0x4386, 0x4aa3, {0xb7, 0x3d, 0xb8, 0x04, 0xe5, 0xb6, 0x3b, 0x23}};
} // namespace ToastABI
using namespace ToastABI;

namespace {
ComPtr<IUserNotificationListener> listener;
ComPtr<IAsyncOperation<Access>> permission;
ComPtr<IAsyncOperation<Notifications*>> pending;

// On the controller thread, never wait for a prompt or a read. The slow timer
// checks again on its next tick. Stopping the dock also cancels either operation.
AsyncStatus status(IInspectable* operation, bool cancel = false) {
    ComPtr<IAsyncInfo> info;
    AsyncStatus state;
    if (FAILED(operation->QueryInterface(IID_PPV_ARGS(&info))) || FAILED(info->get_Status(&state))) return Error;
    if (cancel && state == Started) info->Cancel();
    return state;
}

NotificationCounts countToasts(Notifications* list) {
    NotificationCounts counts;
    UINT32 size = 0;
    if (FAILED(list->get_Size(&size))) return {};
    for (UINT32 i = 0; i < size; ++i) {
        ComPtr<ToastABI::IUserNotification> toast;
        ComPtr<IAppInfo> app;
        if (FAILED(list->GetAt(i, &toast)) || !toast || FAILED(toast->get_AppInfo(&app)) || !app) continue;
        // Only the sender matters. Never open the notification or read its text.
        ComPtr<IAppDisplayInfo> display;
        HSTRING id = nullptr, name = nullptr;
        app->get_AppUserModelId(&id);
        if (SUCCEEDED(app->get_DisplayInfo(&display)) && display) display->get_DisplayName(&name);
        if (id || name) ++counts[{WindowsGetStringRawBuffer(id, nullptr), WindowsGetStringRawBuffer(name, nullptr)}];
        WindowsDeleteString(name);
        WindowsDeleteString(id);
    }
    return counts;
}
} // namespace

void notificationsStart() {
    if (FAILED(RoInitialize(RO_INIT_SINGLETHREADED))) return;
    HStringReference type(L"Windows.UI.Notifications.Management.UserNotificationListener");
    ComPtr<IUserNotificationListenerStatics> factory;
    if (FAILED(RoGetActivationFactory(type.Get(), listenerStatics, &factory)) || !factory ||
        FAILED(factory->get_Current(&listener)) || !listener) {
        factory.Reset();
        RoUninitialize();
        return;
    }
    // RequestAccessAsync must run on the UI thread. Don't keep prompting if dismissed.
    static bool asked = false;
    Access access;
    if (!asked && SUCCEEDED(listener->GetAccessStatus(&access)) && access == Access::Unspecified) {
        asked = true;
        listener->RequestAccessAsync(&permission);
    }
    notificationsPoll();
}

void notificationsPoll() {
    if (!listener) return;
    Access access;
    if (permission) {
        AsyncStatus state = status(permission.Get());
        if (state == Started) return;
        bool granted = state == Completed && SUCCEEDED(permission->GetResults(&access)) && access == Access::Allowed;
        permission.Reset();
        if (!granted) return;
    }
    if (FAILED(listener->GetAccessStatus(&access)) || access != Access::Allowed) {
        if (pending) status(pending.Get(), true);
        pending.Reset();
        dockNotifications({});
        return;
    }
    // NotificationChanged can require package identity. This standalone exe instead
    // alternates starting a read and collecting it on the next one-second tick.
    if (!pending) {
        if (FAILED(listener->GetNotificationsAsync(NotificationKinds::Toast, &pending)) || !pending) dockNotifications({});
        return;
    }
    AsyncStatus state = status(pending.Get());
    if (state == Started) return;
    ComPtr<Notifications> list;
    bool ready = state == Completed && SUCCEEDED(pending->GetResults(&list)) && list;
    pending.Reset();
    dockNotifications(ready ? countToasts(list.Get()) : NotificationCounts{});
}

void notificationsStop() {
    if (!listener) return;
    if (permission) status(permission.Get(), true);
    if (pending) status(pending.Get(), true);
    permission.Reset();
    pending.Reset();
    listener.Reset();
    RoUninitialize();
}
