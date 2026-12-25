#include "apps/shell/organizer_session.h"
#include "platform/windows/organizer/organizer_text.h"
#include "platform/windows/organizer/desktop_organizer_source.h"
#include "platform/windows/organizer/organizer_icons.h"
#include "platform/windows/organizer/organizer_view.h"
#include <shlobj.h>
#include <shobjidl.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
using namespace lume;
using namespace lume::platform::windows;
namespace {
void Check(bool ok,const char* reason){if(!ok){std::cerr<<"FAIL: "<<reason<<'\n';std::exit(1);}}
void Pump(){MSG message{};while(PeekMessageW(&message,nullptr,0,0,PM_REMOVE)){TranslateMessage(&message);DispatchMessageW(&message);}}
template<class F> bool Until(F condition){const auto deadline=GetTickCount64()+7000;while(!condition()&&GetTickCount64()<deadline){Pump();Sleep(10);}return condition();}
struct Files:settings::IFileStore {
    std::map<std::string,std::string> data;bool fail=false;unsigned writes=0;
    bool Read(const std::string& p,std::string& value)const override{auto found=data.find(p);if(found==data.end())return false;value=found->second;return true;}
    bool Exists(const std::string& p)const override{return data.count(p)!=0;}
    bool Write(const std::string& p,const std::string& value)override{if(fail)return false;++writes;data[p]=value;return true;}
    bool Rename(const std::string& a,const std::string& b)override{if(fail||!Exists(a))return false;data[b]=data[a];data.erase(a);return true;}
    bool Remove(const std::string& p)override{data.erase(p);return true;}
};
const organizer::Collection* Role(const shell::OrganizerSession& session,organizer::DesktopRole role){
    for(const auto& c:session.Snapshot().collections)if(c.desktopRole==role)return &c;
    return nullptr;
}
void Link(const std::filesystem::path& file,const std::filesystem::path& target){
    IShellLinkW* link=nullptr;Check(SUCCEEDED(CoCreateInstance(CLSID_ShellLink,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&link))),"create local shortcut fixture");
    Check(SUCCEEDED(link->SetPath(target.c_str())),"set fixture shortcut target");IPersistFile* persist=nullptr;
    Check(SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&persist)))&&SUCCEEDED(persist->Save(file.c_str(),TRUE)),"save fixture shortcut");persist->Release();link->Release();
}
void Tab(shell::OrganizerSession& session,std::size_t index){
    const auto hwnd=session.Handle();RECT r{};GetClientRect(hwnd,&r);const auto dpi=GetDpiForWindow(hwnd);
    OrganizerViewState view;
    for (const auto* tab : organizer::Tabs(session.Snapshot(),"default")) view.tabs.push_back(OrganizerWide(tab->title));
    view.activeTab=index?0:1;
    const auto* active=organizer::ActiveTab(session.Snapshot(),"default");
    const auto layout=LayoutOrganizer(static_cast<float>(r.right)*96/dpi,static_cast<float>(r.bottom)*96/dpi,*active,view);
    Check(index<layout.tabs.size(),"grouped header contains requested tab");
    const auto& tab=layout.tabs[index];const auto point=MAKELPARAM(
        static_cast<int>((tab.x+tab.width/2)*dpi/96),static_cast<int>((tab.y+tab.height/2)*dpi/96));
    SendMessageW(hwnd,WM_LBUTTONDOWN,0,point);SendMessageW(hwnd,WM_LBUTTONUP,0,point);Pump();
}
}
int main(){
    Check(SUCCEEDED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED)),"COM");
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    wchar_t executable[32768]{};GetModuleFileNameW(nullptr,executable,32768);
    const auto fixture=std::filesystem::path(executable).parent_path()/L"organizer-desktop-fixtures"/std::to_wstring(GetCurrentProcessId());
    const auto user=fixture/L"Desktop",common=fixture/L"Public Desktop";
    std::filesystem::create_directories(user/L"Folder");std::filesystem::create_directories(common);
    for(const auto* name:{L"report.docx",L"photo.png",L"movie.mp4",L"tool.exe",L"hidden.txt"})std::ofstream(user/name)<<"fixture";
    SetFileAttributesW((user/L"hidden.txt").c_str(),FILE_ATTRIBUTE_HIDDEN);
    Link(common/L"Lume.lnk",executable);Link(user/L"Folder link.lnk",user/L"Folder");Link(user/L"Document link.lnk",user/L"report.docx");
    std::ofstream(user/L"Folder"/L"nested.txt")<<"not a desktop entry";
    std::ofstream(fixture/L"outside.mp4")<<"not a desktop entry";
    Files files;unsigned attention=0;
    {
        shell::OrganizerSession session(GetModuleHandleW(nullptr),"organizer.json",[&](const auto&,bool value){attention+=value?1:0;},[]{},&files,{},{},true,{user.wstring(),common.wstring()});
        Check(session.Restore()&&!session.Running()&&files.writes==0,"fresh defaults remain disabled and do not scan or write");
        using R = organizer::DesktopRole;
        const auto count=[&](R role){return Role(session,role)->items.size();};
        Check(session.Snapshot().collections.size()==6 && Role(session,R::Files)->title==u8"文件" &&
            Role(session,R::Shortcuts)->title==u8"快捷方式","fresh grouped desktop has six tabs");
        Check(session.HandlePage(ui::PageCommand::OrganizerEnable).has_value(),"enable organizer");
        const auto foldersId=Role(session,R::Folders)->id;
        Check(session.Handle() && !session.Handle(foldersId) && organizer::Tabs(session.Snapshot(),"default").size()==6,
            "one native window contains all six categories");
        const auto settings=session.State();
        Check(settings.find(L"\"autoOrganize\":true")!=std::wstring::npos &&
            settings.find(L"\"instances\":6")!=std::wstring::npos && settings.find(L"classification")==std::wstring::npos,
            "one startup preference, all categories");
        Check(session.HandlePage(ui::ParsePageCommand(L"v1|organizer|instance|2")) &&
            organizer::ActiveTab(session.Snapshot(),"default")->id==foldersId,"settings select the second tab");
        session.HandlePage(ui::ParsePageCommand(L"v1|organizer|instance|1"));
        Check(Until([&]{return count(R::Files)==1 && count(R::Folders)==1 && count(R::Images)==1 &&
            count(R::Archives)==0 && count(R::Shortcuts)==3 && count(R::Other)==2;}),
            "scan actual user and public desktops, group shortcuts by link instead of target");
        const auto hwnd=session.Handle();
        Tab(session,1);
        Check(organizer::ActiveTab(session.Snapshot(),"default")->id==foldersId && session.Handle()==hwnd,"same window switches tabs");
        Tab(session,0);
        Check(organizer::ActiveTab(session.Snapshot(),"default")->id=="default","return to Files");
        for (const auto& tab : session.Snapshot().collections) {
            Check(tab.iconScale==70,"all tabs share default scale");
            for (const auto& item : tab.items)
                Check(item.desktop && std::filesystem::path(OrganizerWide(item.path)).parent_path()!=fixture,
                    "only immediate desktop entries");
        }
        const auto shortcutId=Role(session,R::Shortcuts)->items.front().id;
        const auto writes=files.writes;
        session.SynchronizeDesktop({});
        Check(files.writes==writes && Role(session,R::Shortcuts)->items.front().id==shortcutId,
            "incomplete source never removes or saves references");
        for (unsigned i=0;i<300;++i) std::ofstream(user/(L"many-"+std::to_wstring(i)+L".txt"))<<"capacity fixture";
        std::filesystem::rename(user/L"report.docx",user/L"renamed.docx");
        std::filesystem::remove(user/L"photo.png");
        std::ofstream(user/L"new.zip")<<"new archive";
        SHChangeNotify(SHCNE_UPDATEDIR,SHCNF_PATHW|SHCNF_FLUSH,user.c_str(),nullptr);
        const auto pumpFor=[](ULONGLONG ms){
            const auto until=GetTickCount64()+ms;
            while(GetTickCount64()<until){ Pump();Sleep(10); }
        };
        pumpFor(650);
        Check(count(R::Files)==0 && count(R::Images)==0 && count(R::Archives)==0 &&
              files.writes>writes && Role(session,R::Shortcuts)->items.front().id==shortcutId,
            "desktop changes prune missing entries without collecting new files");
        const auto reconciled=files.writes;
        for (unsigned n=0; n<4; ++n) {
            const auto folder=user/(L"new-folder-"+std::to_wstring(n));
            std::filesystem::create_directory(folder);
            SHChangeNotify(SHCNE_MKDIR, SHCNF_PATHW|SHCNF_FLUSH, folder.c_str(), nullptr);
            pumpFor(450);
            Check(count(R::Folders)==1 && count(R::Files)==0 && files.writes==reconciled,
                "creating a folder leaves the previous collection and user layout intact");
            std::filesystem::remove(folder);
            SHChangeNotify(SHCNE_RMDIR, SHCNF_PATHW|SHCNF_FLUSH, folder.c_str(), nullptr);
            pumpFor(450);
            Check(count(R::Folders)==1 && files.writes==reconciled,
                "removing a new folder preserves the collected references");
        }
        Check(session.HandlePage(ui::ParsePageCommand(L"v1|organizer|autoOrganize|false")) && !session.Snapshot().autoOrganize,
            "turn off auto organize");
        session.SynchronizeDesktop({{},true});
        Check(count(R::Images)==0 && count(R::Files)==0,"disabled ignores even a late complete scan");
        files.fail=true;
        session.HandlePage(ui::PageCommand::OrganizerAutoOn);
        files.fail=false;
        pumpFor(350);
        Check(!session.Snapshot().autoOrganize && count(R::Files)==0,"failed save cancels any pending scan");
        Check(std::filesystem::exists(user/L"movie.mp4") && std::filesystem::exists(common/L"Lume.lnk") &&
            std::filesystem::exists(user/L"Folder"/L"nested.txt"),"preserve desktop originals");
        Check(attention==0,"background organization never requests a settings window");
        session.HandlePage(ui::ParsePageCommand(L"v1|organizer|iconScale|83"));
        session.HandlePage(ui::PageCommand::OrganizerLiquidGlass);
        const auto dpi=GetDpiForWindow(hwnd);
        RECT before{};
        GetWindowRect(hwnd,&before);
        SetWindowPos(hwnd,nullptr,before.left+11,before.top+13,MulDiv(180,dpi,96),MulDiv(500,dpi,96),SWP_NOACTIVATE|SWP_NOZORDER);
        SendMessageW(hwnd,WM_EXITSIZEMOVE,0,0);
        session.HandlePage(ui::ParsePageCommand(L"v1|organizer|instance|2"));
        Check(Role(session,R::Files)->bounds->width==180,"save narrow window bounds");
        session.Shutdown();
    }
    {
        using R = organizer::DesktopRole;
        shell::OrganizerSession restored(GetModuleHandleW(nullptr),"organizer.json",{},[]{},&files,{},{},true,{user.wstring(),common.wstring()});
        Check(restored.Restore() && restored.Running() && !restored.Snapshot().autoOrganize,"restore disabled startup scan");
        const auto deadline=GetTickCount64()+550;
        while(GetTickCount64()<deadline){Pump();Sleep(10);}
        const auto* group=Role(restored,R::Files);
        Check(group->items.empty() && group->iconScale==83 && !group->frosted && group->bounds &&
              group->bounds->width==180 && group->bounds->height==500 &&
              organizer::ActiveTab(restored.Snapshot(),"default")->desktopRole==R::Folders,
              "off keeps all saved entries, geometry, style and selected tab");
        const auto shortcut = ui::ParsePageCommand(L"v1|organizer|organizeShortcut|1655");
        restored.HandlePage(shortcut);
        Check(restored.Snapshot().organizeShortcutCode == 1655, "save shortcut with startup grouping off");
        Check(RegisterHotKey(nullptr, 17, MOD_CONTROL | MOD_SHIFT, VK_F10), "reserve conflict fixture");
        const auto conflict = restored.HandlePage(ui::ParsePageCommand(L"v1|organizer|organizeShortcut|1657"));
        UnregisterHotKey(nullptr, 17);
        Check(conflict && conflict->find(L"shortcut") != std::wstring::npos &&
              restored.Snapshot().organizeShortcutCode == 1655, "conflict keeps old shortcut");
        const HWND source = FindWindowExW(HWND_MESSAGE, nullptr, L"LumeDesktopOrganizerSource", nullptr);
        Check(source != nullptr, "shortcut listener works without startup scan");
        const auto press = [&]{SendMessageW(source, WM_HOTKEY, 1, MAKELPARAM(MOD_CONTROL | MOD_SHIFT, VK_F8));};
        restored.HandlePage(ui::PageCommand::OrganizerCaptureBegin);
        press();
        Sleep(100);
        Pump();
        Check(Role(restored,R::Files)->items.empty(), "capture suspends shortcut");
        restored.HandlePage(ui::PageCommand::OrganizerCaptureEnd);
        press();
        press();
        Check(Until([&]{return Role(restored,R::Files)->items.size()==301 &&
            Role(restored,R::Archives)->items.size()==1;}), "shortcut groups new entries with startup disabled");
        Check(!restored.Snapshot().autoOrganize && restored.Snapshot().organizeShortcutCode == 1655,
            "manual grouping preserves settings");
        std::filesystem::remove(user/L"new.zip");
        std::ofstream(user/L"later.zip")<<"uncollected";
        SendMessageW(restored.Handle(), WM_SETTINGCHANGE, SPI_SETWORKAREA, 0);
        Check(Until([&]{return Role(restored,R::Archives)->items.empty();}),
            "manual grouping reconciles a deleted entry on work-area changes");
        std::filesystem::remove(user/L"later.zip");
        std::ofstream(user/L"new.zip")<<"new archive";
        restored.HandlePage(ui::PageCommand::OrganizerAutoOn);
        Check(Until([&]{return Role(restored,R::Files)->items.size()==301 && Role(restored,R::Images)->items.empty() &&
            Role(restored,R::Archives)->items.size()==1;}),"turning on applies the complete desktop once");
        std::ofstream(user/L"startup.pdf")<<"added after initial scan";
    }
    {
        shell::OrganizerSession restarted(GetModuleHandleW(nullptr),"organizer.json",{},[]{},&files,{},{},true,{user.wstring(),common.wstring()});
        Check(restarted.Restore() && restarted.Snapshot().autoOrganize &&
            Until([&]{return Role(restarted,organizer::DesktopRole::Files)->items.size()==302;}),
            "next launch organizes files added during the last session");
        Check(restarted.Snapshot().organizeShortcutCode == 1655, "shortcut survives restart");
        restarted.HandlePage(ui::PageCommand::OrganizerShortcutFirst);
        Check(!restarted.Snapshot().organizeShortcutCode &&
            RegisterHotKey(nullptr, 17, MOD_CONTROL | MOD_SHIFT, VK_F8), "clear releases shortcut");
        UnregisterHotKey(nullptr, 17);
        restarted.HandlePage(ui::PageCommand::OrganizerDisable);
        Check(!restarted.Running() && OrganizerIconCache::ActiveWorkers()==0,"disable releases windows and icon workers");
    }
    CoUninitialize();
    std::cout<<"PASS six fixed categories, launch-only scan, disable, rollback, shortcuts and persistence\n";
}
