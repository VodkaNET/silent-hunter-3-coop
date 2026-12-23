#pragma once
#include <windows.h>
#include <array>
#include <string>
#include <vector>
#include <optional>
#include <future>
#include <atomic>
#include <memory>

namespace sh3::camera {
struct Vector { float x=0, y=0, z=0; };
struct Transform {
    Vector right, up, forward, position;
    bool valid() const;
    Vector local(Vector world) const;
};
struct Target {
    DWORD address=0;
    std::string name;
    Vector position;
    Vector forward{};
};
struct Fleet {
    size_t self=0;
    bool formation=false;
    std::vector<std::string> units;
};
struct Index {
    DWORD pid=0;
    bool supported=false;
    size_t models=0;
    std::vector<Target> slots;
};
Vector viewpoint(Vector origin, Vector direction);
std::vector<Target> match(const Fleet& fleet, const std::vector<Target>& models, Vector eye);
std::optional<size_t> next(const std::vector<Target>& slots, size_t self, size_t previous, unsigned present);

enum class Result { moved, noTarget, inactive, unsupported };
class Camera {
public:
    ~Camera();
    void reset();
    void prepare(DWORD pid, Fleet fleet);
    bool busy();
    Result jump(unsigned present);
    size_t slot() const { return previous_; }
    std::string summary() const;
private:
    Index index_;
    Fleet fleet_;
    size_t previous_=0;
    int mode_=-1;
    std::shared_ptr<std::atomic_bool> cancel_;
    std::future<Index> search_;
};
} // namespace sh3::camera
