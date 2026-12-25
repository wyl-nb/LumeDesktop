#include "platform/windows/organizer/desktop_organizer_source.h"
#include "platform/windows/organizer/organizer_text.h"
#include "platform/windows/desktop_icons/desktop_icons_port.h"
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <filesystem>
#include <map>
#include <set>
#include <thread>
namespace lume::platform::windows {
namespace {
constexpr UINT Ready = WM_APP + 0x6c2;
constexpr UINT_PTR ApplyTimer = 1;
constexpr UINT DesktopChanged = WM_APP + 0x6c3;
constexpr UINT_PTR RefreshTimer = 2;
constexpr UINT_PTR ViewTimer = 3;
constexpr int OrganizeHotkey = 1;
using Path = std::filesystem::path;
bool SamePath(const Path& left,const Path& right) {
    const auto a=left.lexically_normal().wstring(),b=right.lexically_normal().wstring();
    return CompareStringOrdinal(a.c_str(),-1,b.c_str(),-1,TRUE)==CSTR_EQUAL;
}
std::string Id(){
    GUID guid{};wchar_t text[40]{};
    if(FAILED(CoCreateGuid(&guid))||!StringFromGUID2(guid,text,40))return {};
    return OrganizerUtf8(std::wstring_view(text+1,36));
}
std::vector<std::wstring> DesktopRoots(const std::vector<std::wstring>& roots,bool& complete){
    if(!roots.empty())return roots;
    std::vector<std::wstring> directories;
    for(const auto* folderId:{&FOLDERID_Desktop,&FOLDERID_PublicDesktop}){
        PWSTR raw=nullptr;
        if(FAILED(SHGetKnownFolderPath(*folderId,KF_FLAG_DONT_VERIFY,nullptr,&raw))||!raw)complete=false;
        else directories.emplace_back(raw);
        CoTaskMemFree(raw);
    }
    return directories;
}
organizer::DesktopSnapshot ScanDesktop(const std::atomic_bool& stop,const std::vector<std::wstring>& directories,
                                       bool explicitRoots = false){
    organizer::DesktopSnapshot result;result.complete=true;std::set<std::string> paths;
    std::size_t sourceBytes=0;
    for(const auto& root:directories){
        if(stop){result.complete=false;break;}
        const std::filesystem::path directory(root);
        std::error_code error;
        if (!std::filesystem::exists(directory, error)) {
            if (error || explicitRoots) result.complete = false;
            continue;
        }
        std::filesystem::directory_iterator it(directory,error),end;
        for(;!error&&it!=end;it.increment(error)){
            if(stop){result.complete=false;break;}
            const auto path=it->path();
            const auto attributes=GetFileAttributesW(path.c_str());
            if(attributes==INVALID_FILE_ATTRIBUTES){result.complete=false;continue;}
            const auto normalized=organizer::NormalizeLocalPath(OrganizerUtf8(path.wstring()));
            if(!normalized)continue;
            const auto key=OrganizerPathKey(*normalized);
            if (attributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) continue;
            if (!paths.insert(key).second) continue;
            const auto extension=OrganizerPathKey(path.extension().u8string());
            const bool directoryEntry=(attributes&FILE_ATTRIBUTE_DIRECTORY)!=0;
            const auto kind=directoryEntry?organizer::ItemKind::Folder:
                extension==".lnk"?organizer::ItemKind::Shortcut:organizer::ItemKind::File;
            const auto name=organizer::DisplayName(*normalized,kind);
            const auto bytes = normalized->size() + name.size() + sizeof(organizer::Item) + 36;
            // A failed/incomplete scan never replaces saved references. This
            // is a memory budget, independent of per-tab item counts.
            if(bytes>organizer::MaxStateBytes-sourceBytes){result.complete=false;break;}
            sourceBytes+=bytes;
            const auto id=Id();if(id.empty()){result.complete=false;break;}
            result.entries.push_back({id, *normalized, name, kind, true});
        }
        if(error)result.complete=false;
    }
    std::sort(result.entries.begin(),result.entries.end(),[](const auto& a,const auto& b){
        return OrganizerSearchKey(a.name)<OrganizerSearchKey(b.name);
    });
    return result;
}
organizer::DesktopSnapshot ReadDesktop(const std::atomic_bool& stop, const std::vector<std::wstring>& roots) {
    bool complete = true;
    auto directories = DesktopRoots(roots, complete);
    if (!complete || directories.empty()) return {};
    return ScanDesktop(stop, directories, !roots.empty());
}
}
struct DesktopOrganizerSource::Impl {
    Impl(HINSTANCE instance,Receive receive,std::vector<std::wstring> roots)
        :instance(instance),receive(std::move(receive)),roots(std::move(roots)){}
    ~Impl(){Stop();}
    static LRESULT CALLBACK Procedure(HWND hwnd,UINT message,WPARAM w,LPARAM l){
        auto* self=reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
        if(message==WM_NCCREATE){self=static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));}
        if (self && message == DesktopChanged) {
            self->WatchView();
            self->RefreshLayout();
            return 0;
        }
        if (self && message == WM_TIMER && (w == RefreshTimer || w == ViewTimer)) {
            KillTimer(hwnd, w);
            if (w == ViewTimer) KillTimer(hwnd, RefreshTimer);
            if (self->started) {
                if (self->scanning) self->refreshPending = true;
                else self->Scan(false, true);
            }
            return 0;
        }
        if (self && (message == Ready || (message == WM_TIMER && w == ApplyTimer))) {
            if (!self->scanning) return 0;
            KillTimer(hwnd, ApplyTimer);
            if (self->worker.joinable()) self->worker.join();
            if (self->stop || !self->snapshot.complete) {
                self->FinishScan();
                return 0;
            }
            if (self->receive && !self->receive(self->snapshot)) {
                if (self->window == hwnd) SetTimer(hwnd, ApplyTimer, 250, nullptr);
            } else {
                self->FinishScan();
            }
            return 0;
        }
        if (self && message == WM_HOTKEY && w == OrganizeHotkey) {
            if (self->shortcut && self->shortcut == (LOWORD(l) * 256u + HIWORD(l))) {
                if (self->scanning) self->repeat = true;
                else self->Scan(true);
            }
            return 0;
        }
        return DefWindowProcW(hwnd, message, w, l);
    }
    bool EnsureWindow() {
        if (window) return true;
        WNDCLASSEXW cls{};
        cls.cbSize = sizeof(cls);
        cls.hInstance = instance;
        cls.lpfnWndProc = Procedure;
        cls.lpszClassName = L"LumeDesktopOrganizerSource";
        if (!RegisterClassExW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        window = CreateWindowExW(0, cls.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, instance, this);
        return window != nullptr;
    }
    bool SetShortcut(unsigned code) {
        if (shortcut == code) return true;
        if (code && !EnsureWindow()) return false;
        const auto previous = shortcut;
        if (previous) UnregisterHotKey(window, OrganizeHotkey);
        shortcut = 0;
        if (!code) return true;
        const auto bind = [this](unsigned value) {
            if (!RegisterHotKey(window, OrganizeHotkey, value / 256 | MOD_NOREPEAT, value % 256))
                return false;
            shortcut = value;
            return true;
        };
        if (bind(code)) return true;
        if (previous) bind(previous);
        return false;
    }
    // Explorer can rebuild the desktop list after the file notification has
    // finished. A whole-view event has child ID zero. Per-item events include
    // our own positioning operations and must not trigger another scan.
    static void CALLBACK ViewChanged(HWINEVENTHOOK hook, DWORD, HWND hwnd, LONG object, LONG child, DWORD, DWORD) {
        if (object != OBJID_CLIENT || child != CHILDID_SELF) return;
        const auto it = viewHooks.find(hook);
        if (it == viewHooks.end()) return;
        auto* self = it->second;
        if (self->started && self->view.list == hwnd)
            SetTimer(self->window, ViewTimer, 75, nullptr);
    }
    void StopWatchingView() {
        if (!viewHook) return;
        viewHooks.erase(viewHook);
        UnhookWinEvent(viewHook);
        viewHook = nullptr;
        view = {};
    }
    void WatchView() {
        if (!roots.empty() || (viewHook && ValidDesktopIconsTarget(view))) return;
        StopWatchingView();
        const auto desktops = FindDesktopIconsTargets();
        if (desktops.empty()) return;
        view = desktops.front();
        viewHook = SetWinEventHook(EVENT_OBJECT_CREATE, EVENT_OBJECT_DESTROY, nullptr, ViewChanged,
                                   view.process, view.thread, WINEVENT_OUTOFCONTEXT);
        if (viewHook) viewHooks.emplace(viewHook, this);
    }
    void WatchDesktop() {
        WatchView();
        bool complete = true;
        for (const auto& root : DesktopRoots(roots, complete)) {
            PIDLIST_ABSOLUTE path = nullptr;
            if (FAILED(SHParseDisplayName(root.c_str(), nullptr, &path, 0, nullptr)) || !path) continue;
            const SHChangeNotifyEntry entry{path, FALSE};
            const auto id = SHChangeNotifyRegister(window, SHCNRF_InterruptLevel | SHCNRF_ShellLevel,
                SHCNE_CREATE | SHCNE_DELETE | SHCNE_MKDIR | SHCNE_RMDIR | SHCNE_RENAMEITEM |
                SHCNE_RENAMEFOLDER | SHCNE_UPDATEDIR, DesktopChanged, 1, &entry);
            CoTaskMemFree(path);
            if (id) watches.push_back(id);
        }
    }
    void RefreshLayout() {
        if (started) SetTimer(window, RefreshTimer, 300, nullptr);
    }
    bool Start() {
        if (started) return true;
        if (!EnsureWindow()) return false;
        started = true;
        WatchDesktop();
        return scanning || Scan(false);
    }
    bool Scan(bool onDemand, bool layoutOnly = false) {
        if (onDemand && !started) {
            started = true;
            WatchDesktop();
        }
        manual = onDemand;
        refresh = layoutOnly;
        scanning = true;
        stop = false;
        try {
            worker = std::thread([this] {
                const auto initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                try { snapshot = ReadDesktop(stop,roots); }
                catch (...) { snapshot = {}; }
                if (SUCCEEDED(initialized)) CoUninitialize();
                if (!stop) PostMessageW(window, Ready, 0, 0);
            });
        } catch (...) {
            scanning = false;
            CancelScan();
            return false;
        }
        return true;
    }
    void FinishScan() {
        snapshot = {};
        scanning = false;
        manual = false;
        refresh = false;
        if (repeat) {
            repeat = false;
            refreshPending = false;
            Scan(true);
        } else if (refreshPending && started) {
            refreshPending = false;
            Scan(false, true);
        }
    }
    void CancelScan() {
        stop = true;
        repeat = false;
        started = false;
        refreshPending = false;
        for (const auto id : watches) SHChangeNotifyDeregister(id);
        watches.clear();
        StopWatchingView();
        if (window) {
            KillTimer(window, ApplyTimer);
            KillTimer(window, RefreshTimer);
            KillTimer(window, ViewTimer);
        }
        if (worker.joinable()) worker.join();
        FinishScan();
        MSG pending{};
        while (window && PeekMessageW(&pending, window, Ready, Ready, PM_REMOVE)) {}
    }
    void Stop() {
        CancelScan();
        SetShortcut(0);
        if (window) DestroyWindow(window);
        window = nullptr;
    }
    HINSTANCE instance;
    Receive receive;
    HWND window = nullptr;
    unsigned shortcut = 0;
    bool started = false;
    bool scanning = false;
    bool manual = false;
    bool repeat = false;
    bool refresh = false, refreshPending = false;
    std::vector<ULONG> watches;
    DesktopIconsTarget view{};
    HWINEVENTHOOK viewHook = nullptr;
    static inline thread_local std::map<HWINEVENTHOOK, Impl*> viewHooks;
    const std::vector<std::wstring> roots;
    std::atomic_bool stop{true};
    std::thread worker;
    organizer::DesktopSnapshot snapshot;
};
DesktopOrganizerSource::DesktopOrganizerSource(HINSTANCE instance,Receive receive,std::vector<std::wstring> roots)
    :impl_(std::make_unique<Impl>(instance,std::move(receive),std::move(roots))){}
DesktopOrganizerSource::~DesktopOrganizerSource()=default;
bool DesktopOrganizerSource::Start(){return impl_->Start();}
void DesktopOrganizerSource::RefreshLayout(){impl_->RefreshLayout();}
bool DesktopOrganizerSource::SetShortcut(unsigned code){return impl_->SetShortcut(code);}
bool DesktopOrganizerSource::ManualScan() const{return impl_->manual;}
bool DesktopOrganizerSource::LayoutOnly() const{return impl_->refresh;}
void DesktopOrganizerSource::CancelScan(){impl_->CancelScan();}
void DesktopOrganizerSource::Stop(){impl_->Stop();}
bool DesktopOrganizerSource::CanRecycle(const std::vector<std::string>& paths) const {
    if(paths.empty())return false;
    bool complete=true;
    const auto roots=DesktopRoots(impl_->roots,complete);
    for(const auto& path:paths){
        const auto normalized=organizer::NormalizeLocalPath(path);
        if(!normalized || *normalized!=path || path.back()=='.' || path.back()==' ')return false;
        const auto parent=std::filesystem::path(OrganizerWide(path)).parent_path().wstring();
        if(std::any_of(roots.begin(),roots.end(),[&](const auto& root){return SamePath(parent,root);}))continue;
        return false;
    }
    return true;
}
std::vector<std::string> DesktopOrganizerSource::Recycle(HWND owner,const std::vector<std::string>& paths) const {
    if(!CanRecycle(paths))return {};
    Microsoft::WRL::ComPtr<IFileOperation> operation;
    if(FAILED(CoCreateInstance(CLSID_FileOperation,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&operation))) ||
       FAILED(operation->SetOwnerWindow(owner)) ||
       FAILED(operation->SetOperationFlags(FOF_ALLOWUNDO|FOFX_RECYCLEONDELETE|FOFX_ADDUNDORECORD|FOF_WANTNUKEWARNING)))return {};
    std::vector<std::string> queued;
    for(const auto& path:paths){
        const auto wide=OrganizerWide(path);
        Microsoft::WRL::ComPtr<IShellItem> item;
        if(GetFileAttributesW(wide.c_str())!=INVALID_FILE_ATTRIBUTES &&
           SUCCEEDED(SHCreateItemFromParsingName(wide.c_str(),nullptr,IID_PPV_ARGS(&item))) &&
           SUCCEEDED(operation->DeleteItem(item.Get(),nullptr)))queued.push_back(path);
    }
    if(queued.empty())return {};
    // The shell can complete part of a selection before the user cancels.
    operation->PerformOperations();
    queued.erase(std::remove_if(queued.begin(),queued.end(),[](const auto& path){
        const auto wide=OrganizerWide(path);
        if(GetFileAttributesW(wide.c_str())!=INVALID_FILE_ATTRIBUTES)return true;
        const auto error=GetLastError();
        return error!=ERROR_FILE_NOT_FOUND && error!=ERROR_PATH_NOT_FOUND;
    }),queued.end());
    return queued;
}
}
