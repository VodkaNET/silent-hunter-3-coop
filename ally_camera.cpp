#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "ally_camera.h"
#include "time_control.h"
#include <tlhelp32.h>
#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstring>

namespace sh3::camera {
namespace {
float dot(Vector a, Vector b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
Vector difference(Vector a, Vector b) { return {a.x-b.x,a.y-b.y,a.z-b.z}; }
float distance(Vector a, Vector b) { return std::hypot(a.x-b.x,a.z-b.z); }
bool finitePoint(Vector v) {
    return std::abs(v.x)<30000000 && std::abs(v.z)<30000000 && std::abs(v.y)<10000;
}
bool equal(const std::string& a,const std::string& b) { return !_stricmp(a.c_str(),b.c_str()); }
bool hull(const std::string& name) {
    return !_strnicmp(name.c_str(),"NSS_Uboat",9) && name.find('_',9)==name.npos;
}
}

bool Transform::valid() const {
    return finitePoint(position) && std::abs(dot(right,right)-1)<.025f &&
        std::abs(dot(up,up)-1)<.025f && std::abs(dot(forward,forward)-1)<.025f &&
        std::abs(dot(right,up))<.025f && std::abs(dot(right,forward))<.025f &&
        std::abs(dot(up,forward))<.025f;
}

Vector Transform::local(Vector world) const {
    const auto v=difference(world,position);
    return {dot(right,v),dot(up,v),dot(forward,v)};
}

// SH3 models use ten metres per render unit. For example, the VIIC
// rudders and bow planes are at z=-3.027 and z=+2.450 respectively.
Vector viewpoint(Vector origin, Vector direction) {
    return {origin.x-4.5f*direction.x,origin.y+.7f-4.5f*direction.y,origin.z-4.5f*direction.z};
}

std::vector<Target> match(const Fleet& fleet, const std::vector<Target>& models, Vector eye) {
    const size_t count=fleet.units.size();
    std::vector<Target> slots(count);
    if (count<2 || count>8 || fleet.self>=count) return slots;
    for (size_t i=0;i<count;++i) {
        for (const auto& model:models) {
            if (!equal(model.name,fleet.units[i])) continue;
            if (slots[i].address) { slots[i]={}; break; }
            slots[i]=model;
        }
    }
    // Some builds keep the hull model name instead of the mission label.
    // Only the generated patrol has our known 120 m departure formation.
    if (!fleet.formation || !finitePoint(eye)) return slots;
    constexpr float spacing=12.f;
    std::vector<Target> boats;
    for (const auto& item:models) {
        if (!hull(item.name) && std::none_of(slots.begin(),slots.end(),
            [&](const Target& t){return t.address==item.address;})) continue;
        if (std::abs(item.position.y-eye.y)>8 || distance(item.position,eye)>spacing*count+6) continue;
        if (std::none_of(boats.begin(),boats.end(),[&](const Target& other){
            return distance(item.position,other.position)<.5f;
        })) boats.push_back(item);
    }
    if (boats.size()<count || boats.size()>32) return slots;
    bool aligned=false;
    std::vector<Target> unique;
    for (const auto& first:boats) for (const auto& second:boats) {
        const auto step=difference(second.position,first.position);
        if (std::abs(distance(first.position,second.position)-spacing)>1.2f) continue;
        const bool ahead=dot(step,first.forward)>.9f*spacing;
        std::vector<Target> line;
        for (size_t i=0;i<count;++i) {
            Vector expected{first.position.x+step.x*float(i),0,first.position.z+step.z*float(i)};
            const auto part=std::find_if(boats.begin(),boats.end(),[&](const Target& target){
                return distance(expected,target.position)<1.5f;
            });
            if (part==boats.end() || (slots[i].address && slots[i].address!=part->address) ||
                (i==fleet.self && distance(eye,part->position)>5.5f)) break;
            line.push_back(*part);
        }
        if (line.size()!=count) continue;
        // A guest in the middle can see a mirrored formation. Generation
        // puts successive slots towards the bow (+Z in local model space).
        if (!unique.empty()) {
            if (ahead==aligned) return slots;
            if (aligned) continue;
        }
        aligned=ahead;
        unique=std::move(line);
    }
    return unique.empty()?slots:unique;
}

std::optional<size_t> next(const std::vector<Target>& slots, size_t self, size_t previous, unsigned present) {
    if (slots.size()>8 || self>=slots.size()) return {};
    for (size_t i=1;i<=slots.size();++i) {
        const auto j=(previous+i)%slots.size();
        if (j!=self && (present&(1u<<j)) && slots[j].address) return j;
    }
    return {};
}

namespace {
struct Layout {
    DWORD manager=0, kernel=0, behavior=0;
    explicit operator bool() const {return manager && kernel && behavior;}
};

template<class T> bool read(HANDLE process,DWORD address,T& value) {
    SIZE_T size=0;
    return address>=0x10000 && address<=0x7fffffffu-sizeof(T) &&
        ReadProcessMemory(process,reinterpret_cast<const void*>(address),&value,sizeof(T),&size) && size==sizeof(T);
}
DWORD pointer(HANDLE game, DWORD address) {
    DWORD value=0;
    return read(game,address,value)?value:0;
}

Layout layout(HANDLE game) {
    verifiedUtilsBase(game);
    Handle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPMODULE,GetProcessId(game)));
    MODULEENTRY32W mod{sizeof(mod)};
    Layout found;
    if (Module32FirstW(snapshot.get(),&mod)) do {
        const auto base=reinterpret_cast<DWORD>(mod.modBaseAddr);
        auto verify=[&](DWORD stamp,DWORD size) {
            IMAGE_DOS_HEADER dos{};
            IMAGE_NT_HEADERS32 nt{};
            return mod.modBaseSize==size && read(game,base,dos) && dos.e_magic==IMAGE_DOS_SIGNATURE &&
                dos.e_lfanew>0 && dos.e_lfanew<4096 && read(game,base+dos.e_lfanew,nt) &&
                nt.Signature==IMAGE_NT_SIGNATURE && nt.FileHeader.TimeDateStamp==stamp &&
                nt.OptionalHeader.SizeOfImage==size;
        };
        if (!_wcsicmp(mod.szModule,L"CameraManager.act") && verify(0x42ae995b,0x8000)) found.manager=base;
        if (!_wcsicmp(mod.szModule,L"Kernel.dll") && verify(0x420b9c98,0x7e000)) found.kernel=base;
        if (!_wcsicmp(mod.szModule,L"CameraBehavior.act") && verify(0x42ae99b5,0x15000)) found.behavior=base;
    } while (Module32NextW(snapshot.get(),&mod));
    return found;
}

struct Object {
    DWORD table, reserved[6], name, controllers, unused, geometry, parent, child, sibling;
    Transform local;
    DWORD changed;
    Transform world;
};
static_assert(offsetof(Object,local)==0x38 && offsetof(Object,world)==0x6c && sizeof(Vector)==12);
std::string objectName(HANDLE game,DWORD address) {
    char name[64]{};
    if (!read(game,address,name)) return {};
    name[63]=0;
    return name;
}

DWORD manager(HANDLE game,const Layout& modules) {
    const auto m=pointer(game,modules.manager+0x6028);
    return m && pointer(game,m)==modules.manager+0x31a0 && pointer(game,m+0x44)==28 ? m : 0;
}

// CCameraManager::ActivateCamera selects one of 28 virtual cameras.
// Validate both the active sAutoPointer and the Cam_Free entry before
// touching the position. Never reparent the camera or change a boat.
DWORD freeView(HANDLE game,const Layout& modules,Object& camera) {
    const auto m=manager(game,modules);
    if (!m || pointer(game,m+0x4c)!=1) return 0;
    const auto table=pointer(game,m+0x48);
    const auto cameraPtr=pointer(game,table+0x30+0x2c);
    const auto ref=pointer(game,m+0x50+0x28);
    if (!cameraPtr || pointer(game,ref)!=cameraPtr || !read(game,cameraPtr,camera) ||
        (camera.table!=modules.kernel+0x56200 && camera.table!=modules.kernel+0x55b60) ||
        !camera.local.valid() || !camera.world.valid()) return 0;
    return cameraPtr;
}

Index locate(DWORD pid,const Fleet& fleet,const std::atomic_bool& stop) {
    Index result;
    result.pid=pid;
    try {
        SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
        Handle process(OpenProcess(PROCESS_QUERY_INFORMATION|PROCESS_VM_READ,FALSE,pid));
        const auto game=process.get();
        const auto modules=layout(game);
        if (!modules) return result;
        result.supported=true;
        const auto m=manager(game,modules);
        if (!m) return result;
        Vector eye{0,20000,0};
        const auto eyeNode=pointer(game,m+0x2c);
        Transform view;
        if (eyeNode && read(game,eyeNode+0x6c,view) && view.valid()) eye=view.position;
        // A single, asynchronous scene snapshot. Keep only matching
        // submarine nodes, never generic ships, contacts or terrain.
        std::vector<Target> found;
        std::vector<char> bytes(512*1024);
        MEMORY_BASIC_INFORMATION region{};
        const DWORD objectTable=modules.kernel+0x56200;
        for (DWORD at=0; !stop && VirtualQueryEx(game,reinterpret_cast<void*>(at),&region,sizeof region);) {
            const auto base=reinterpret_cast<DWORD>(region.BaseAddress);
            const auto limit=base+region.RegionSize;
            if (limit<=at || limit>0x80000000u) break;
            at=limit;
            if (region.State!=MEM_COMMIT || region.Type!=MEM_PRIVATE || region.Protect!=PAGE_READWRITE) continue;
            for (auto block=base;block<limit && !stop;) {
                const auto size=std::min<DWORD>(limit-block,static_cast<DWORD>(bytes.size()));
                SIZE_T got=0;
                if (ReadProcessMemory(game,reinterpret_cast<void*>(block),bytes.data(),size,&got)) {
                    for (DWORD i=0;i+sizeof(DWORD)<=got;i+=4) {
                        DWORD type;
                        std::memcpy(&type,bytes.data()+i,sizeof(type));
                        if (type!=objectTable) continue;
                        Object item{};
                        if (i+sizeof(item)<=got) std::memcpy(&item,bytes.data()+i,sizeof(item));
                        else if (!read(game,block+i,item)) continue;
                        if (!item.name || !item.world.valid()) continue;
                        auto name=objectName(game,item.name);
                        if (!hull(name) && std::none_of(fleet.units.begin(),fleet.units.end(),
                            [&](const auto& unit){ return equal(unit,name); })) continue;
                        found.push_back({block+i,name,item.world.position,item.world.forward});
                    }
                }
                block+=size;
            }
        }
        result.models=found.size();
        result.slots=match(fleet,found,eye);
    } catch (const std::exception&) {}
    return result;
}
} // namespace

Camera::~Camera() { reset(); }
void Camera::reset() {
    if (cancel_) *cancel_=true;
    if (search_.valid()) search_.wait();
    search_={};
    index_={};
    fleet_={};
    previous_=0;
    mode_=-1;
}

void Camera::prepare(DWORD pid,Fleet fleet) {
    const auto start=(index_.pid==pid && fleet_.self==fleet.self && fleet_.units==fleet.units)
        ? previous_ : fleet.self;
    reset();
    if (!pid || fleet.units.size()<2 || fleet.self>=fleet.units.size()) return;
    previous_=start;
    fleet_=fleet;
    cancel_=std::make_shared<std::atomic_bool>(false);
    try {
        search_=std::async(std::launch::async,[pid,fleet,flag=cancel_] {return locate(pid,fleet,*flag);});
    } catch (const std::exception&) {}
}

bool Camera::busy() {
    if (!search_.valid()) return false;
    if (search_.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return true;
    try { index_=search_.get(); } catch (const std::exception&) { index_={}; }
    return false;
}

std::string Camera::summary() const {
    return "mode="+std::to_string(mode_)+" models="+std::to_string(index_.models)+" slots="+std::to_string(
        std::count_if(index_.slots.begin(),index_.slots.end(),[](const auto& t){return t.address!=0;}));
}

Result Camera::jump(unsigned present) {
    if (busy() || !index_.supported) return Result::unsupported;
    try {
        Handle process(OpenProcess(PROCESS_QUERY_INFORMATION|PROCESS_VM_READ|writeAccess,FALSE,index_.pid));
        const auto game=process.get();
        const auto modules=layout(game);
        if (!modules) return Result::unsupported;
        const auto m=manager(game,modules);
        mode_=m ? static_cast<int>(pointer(game,m+0x4c)) : -1;
        Object active{};
        const auto cam=freeView(game,modules,active);
        if (!cam) return Result::inactive;
        while (const auto which=next(index_.slots,fleet_.self,previous_,present)) {
            const auto& target=index_.slots[*which];
            present&=~(1u<<*which);
            Object boat{};
            if (!read(game,target.address,boat) || boat.table!=modules.kernel+0x56200 ||
                objectName(game,boat.name)!=target.name || !boat.world.valid()) continue;
            const auto dir=active.world.forward;
            const auto origin=boat.world.position;
            Vector pos=viewpoint(origin,dir);
            if (active.parent) {
                Transform parent;
                if (!read(game,active.parent+0x6c,parent) || !parent.valid()) return Result::inactive;
                pos=parent.local(pos);
            }
            if (!finitePoint(pos)) continue;
            Object verify{};
            DWORD owner=0;
            GetWindowThreadProcessId(GetForegroundWindow(),&owner);
            if (owner!=index_.pid || freeView(game,modules,verify)!=cam || active.parent!=verify.parent)
                return Result::inactive;
            // CFreeMove::Action marks the local matrix dirty each frame.
            // Write the translation only. Keep the current rotation and zoom.
            SIZE_T written=0;
            if (!WriteProcessMemory(game,reinterpret_cast<void*>(cam+0x5c),&pos,sizeof(pos),&written) ||
                written!=sizeof(pos)) return Result::unsupported;
            previous_=*which;
            return Result::moved;
        }
    } catch (const std::exception&) { return Result::unsupported; }
    return Result::noTarget;
}
} // namespace sh3::camera
