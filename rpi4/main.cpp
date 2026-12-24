// mh4u-rpi4: MH4U on a Raspberry Pi 4 from RetroPie, with no desktop: one full-screen window on KMSDRM, the runtime's own
// Vulkan swapchain (mh4n_swapchain), SDL3's sound and controllers. Only the game: no launcher, no settings screen.
//
//   mh4u-rpi4 GAME.3ds UPDATE.cia LIBRARY.so HOME [the runner's options]
//
// HOME holds game/ (the small files read from the dumps the first time) and user/ (mh4u.ini, the saves, the caches).
//
// One screen, as a desktop game: the game's picture as wide as the TV, the touch screen's menus drawn on it by the game
// (mh4u.ini's single_screen, written with the other defaults the first time). What still needs the touch screen (the
// character's creation, the keyboard, the town's map and the World Map): the right stick's click shows it beside the
// game and hides it again; while it shows, the right stick moves a pointer on it and ZR touches. A mouse touches too.
// MH4U_LAYOUT=single|overlay|side|stacked: the layout at the start (default single).
// Select + Start held for a second, or Esc, ends the game. MH4U_STATS=1: a line about the frames every 5 seconds.
//
// Measurements over SSH, the TV left alone: MH4U_OFFSCREEN=1280x720 composes into an image of that size and shows nothing
// (with SDL_VIDEO_DRIVER=offscreen), and MH4U_DUMP=N writes every Nth composed picture to HOME/dump.
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "config.h"
#include "early_z.h"
#include "gpu/backend/vulkan_access.h"
#include "gpu_driver.h"
#include "input/input_mapper.h"
#include "input_live/live_input.h"
#include "mh4n/host_thread_name.h"
#include "mh4n/options.h"
#include "mh4n/present.h"
#include "mh4n/runtime.h"
#include "platform/platform_native.h"
#include "services/fs/dump_source.h"
#include "shadow_gather.h"
#include "swapchain/presenter.h"

#include "hooks.h"

namespace {

namespace fs = std::filesystem;
namespace rhi = mh4n::gpu::rhi;
namespace sl = mh4n::screen_layout;
using mh4n::u32;
using mh4n::u64;

// The game's screens on their way to the present thread, with the shape of the top one (the hooks may widen it).
class WindowSink final : public mh4n::present::ScreenSink {
public:
    void Publish(const mh4n::present::DisplayFrame& frame) override {
        if (frame.top && frame.top->height != 0) {
            top_width.store((frame.top->width * mh4n::present::kTopHeight + frame.top->height / 2) / frame.top->height);
        }
        game_frame.store(frame.game_frame);
        if (presenter == nullptr) {
            return;
        }
        if (pointer_shown.load() && frame.bottom && frame.bottom->IsCpu() && frame.bottom->Valid()) {
            mh4n::present::DisplayFrame marked = frame;
            marked.bottom->pixels = WithPointer(*frame.bottom);
            presenter->Publish(marked);
            return;
        }
        presenter->Publish(frame);
    }
    bool ScreenHidden(u32 screen) const override {
        return screen == 1 && mode.load() == sl::Mode::Single;
    }

    mh4n::swapchain::Presenter* presenter = nullptr;  // set before the game starts
    std::atomic<sl::Mode> mode{sl::Mode::Overlay};
    std::atomic<u32> top_width{0};
    std::atomic<u32> game_frame{0};
    std::atomic<bool> pointer_shown{false};  // the pad's pointer on the touch screen, at 0..1 of it
    std::atomic<float> pointer_x{0.5f}, pointer_y{0.5f};

private:
    // The touch screen's picture with the pointer on it: a white cross with a dark edge.
    std::shared_ptr<const std::vector<mh4n::u8>> WithPointer(const mh4n::present::ScreenImage& image) const {
        auto pixels = std::make_shared<std::vector<mh4n::u8>>(*image.pixels);
        const int w = static_cast<int>(image.width), h = static_cast<int>(image.height);
        const int unit = std::max(1, h / 240), arm = 7 * unit;
        const int cx = static_cast<int>(pointer_x.load() * static_cast<float>(w));
        const int cy = static_cast<int>(pointer_y.load() * static_cast<float>(h));
        for (int y = std::max(0, cy - arm - unit); y <= std::min(h - 1, cy + arm + unit); ++y) {
            for (int x = std::max(0, cx - arm - unit); x <= std::min(w - 1, cx + arm + unit); ++x) {
                const int dx = std::abs(x - cx), dy = std::abs(y - cy);
                if (std::min(dx, dy) > 2 * unit) {
                    continue;
                }
                const bool inside = std::min(dx, dy) <= unit && std::max(dx, dy) <= arm;
                mh4n::u8* p = pixels->data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + x) * 4;
                p[0] = p[1] = p[2] = inside ? 255 : 0;
            }
        }
        return pixels;
    }
};
WindowSink g_sink;

// The running game's parts the window uses; empty before it starts and after it ends.
struct Game {
    std::mutex mutex;
    mh4n::Runtime* runtime = nullptr;
    std::shared_ptr<mh4n::input_live::LiveInput> input;
    std::shared_ptr<mh4n::platform::NativePlatform> platform;
};
Game g_game;
std::atomic<bool> g_done{false};
std::atomic<int> g_status{0};

void Attach(mh4n::Runtime& rt) {
    if (g_sink.presenter == nullptr) {
        return;
    }
    if (auto* display = mh4n::present::FindDisplay(rt.Interfaces().gpu)) {
        display->AddScreenSink(&g_sink);
        rt.OnFinish([display] { display->RemoveScreenSink(&g_sink); });
    }
    std::lock_guard lock(g_game.mutex);
    g_game.runtime = &rt;
    g_game.input = mh4n::input_live::Find(rt);
    g_game.platform = mh4n::platform::NativePlatform::Find(rt);
}
MH4N_REGISTER(mh4n::BootStep, "zz.rpi4.window", mh4n::BootStep{mh4n::Phase::Started, Attach});

int Fail(const std::string& what) {
    std::fprintf(stderr, "mh4u-rpi4: %s\n", what.c_str());
    SDL_Quit();
    return 2;
}

// The hooks' options as they come here: the upstream app's own defaults, at the 3DS's 30 frames a second. A file the player
// has is never changed.
void WriteDefaultOptions(const std::string& path) {
    if (fs::exists(path)) {
        return;
    }
    std::ofstream(path) << "# frame rate cap: 30 (the 3DS's) to 240\nfps = 30\n"
                           "# the game's picture as wide as the TV (a wider view, nothing stretched)\n"
                           "widescreen = match\nwide_render = 1\n"
                           "# the hunting HUD's sides at the screen's edges\nhud_edges = 1\n"
                           "# the kick and the target camera on ZR and ZL\nkick = ZR\ntarget = ZL\nskip = ZR\n"
                           "# the touch screen's menus on the game's picture (one screen)\nsingle_screen = on\n";
}

int RunGame(const std::vector<std::string>& args) {
    std::vector<const char*> argv;
    for (const std::string& a : args) {
        argv.push_back(a.c_str());
    }
    const mh4n::Options options = mh4n::ParseOptions("runner", static_cast<int>(argv.size()), argv.data());
    if (!options.ok()) {
        return 2;
    }
    mh4n::Runtime runtime;
    const int status = runtime.Boot(options);
    std::lock_guard lock(g_game.mutex);
    g_game.runtime = nullptr;
    g_game.input.reset();
    g_game.platform.reset();
    return status;
}

// SDL3's event as the input mapper reads it (SDL2's numbering: the gamepad's buttons and axes and the scancodes used
// here have the same values in SDL3).
App::InputEvent Translate(const SDL_Event& e) {
    App::InputEvent out;
    using Type = App::InputEvent::Type;
    switch (e.type) {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
        out.type = e.type == SDL_EVENT_KEY_DOWN ? Type::KeyDown : Type::KeyUp;
        out.scancode = static_cast<int>(e.key.scancode);
        out.repeat = e.key.repeat;
        out.mods = e.key.mod;
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        out.type = Type::PadButton;
        out.pad = static_cast<std::int32_t>(e.gbutton.which);
        out.button = e.gbutton.button;
        out.down = e.gbutton.down;
        break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        out.type = Type::PadAxis;
        out.pad = static_cast<std::int32_t>(e.gaxis.which);
        out.axis = e.gaxis.axis;
        out.value = e.gaxis.value;
        break;
    case SDL_EVENT_GAMEPAD_ADDED:
    case SDL_EVENT_GAMEPAD_REMOVED:
        out.type = e.type == SDL_EVENT_GAMEPAD_ADDED ? Type::PadAdded : Type::PadRemoved;
        out.pad = static_cast<std::int32_t>(e.gdevice.which);
        break;
    default:
        break;
    }
    return out;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 5) {
        std::fprintf(stderr, "usage: mh4u-rpi4 GAME.3ds UPDATE.cia LIBRARY.so HOME [options]\noptions:\n%s",
                     mh4n::Usage("runner").c_str());
        return 2;
    }
    const std::string base = argv[1], update = argv[2], library = argv[3], home = argv[4];
    const std::string game = home + "/game", user = home + "/user";
    std::error_code ec;
    fs::create_directories(game, ec);
    fs::create_directories(user + "/cache/pipelines", ec);
    WriteDefaultOptions(user + "/mh4u.ini");
    if (!fs::exists(game + "/source.txt")) {
        std::string error;
        if (!mh4n::fs::dump::PrepareGameFolder(base, update, game, &error)) {
            return Fail("the game's files: " + error);
        }
    }

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) {
        return Fail(std::string("SDL: ") + SDL_GetError());
    }
    int width = 0, height = 0;
    const char* offscreen_size = std::getenv("MH4U_OFFSCREEN");
    const bool offscreen = offscreen_size != nullptr && std::sscanf(offscreen_size, "%dx%d", &width, &height) == 2 &&
                           width > 0 && height > 0;
    SDL_Window* window = nullptr;
    if (!offscreen) {
        window = SDL_CreateWindow("MH4U", 1920, 1080, SDL_WINDOW_VULKAN | SDL_WINDOW_FULLSCREEN);
        if (window == nullptr) {
            return Fail(std::string("the window: ") + SDL_GetError());
        }
        SDL_HideCursor();
        SDL_GetWindowSizeInPixels(window, &width, &height);
    }

    rpi4::SetUpGpuDriver();
    rpi4::SetUpShadowGather();
    rpi4::SetUpEarlyZ();
    // the window's own Vulkan device: the renderer makes its own and gives the screens as pixels
    rhi::InstanceOptions instance_options;
    if (!offscreen) {
        Uint32 count = 0;
        if (const char* const* extensions = SDL_Vulkan_GetInstanceExtensions(&count)) {
            instance_options.extensions.assign(extensions, extensions + count);
        }
    }
    auto instance = rhi::CreateInstance(instance_options);
    if (!instance) {
        return Fail("Vulkan: " + instance.error());
    }
    const VkInstance vk_instance = rhi::NativeInstance(**instance);
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    rhi::BackendOptions backend_options;
    if (!offscreen) {
        if (!SDL_Vulkan_CreateSurface(window, vk_instance, nullptr, &surface)) {
            return Fail(std::string("the window's surface: ") + SDL_GetError());
        }
        backend_options.surface = rhi::SurfaceFrom(surface);
    }
    auto backend = rhi::CreateBackend(*instance, backend_options);
    if (!backend) {
        return Fail("the window's device: " + backend.error());
    }

    const char* layout_name = std::getenv("MH4U_LAYOUT");
    const sl::Mode layout = sl::ParseMode(layout_name != nullptr ? layout_name : "single");
    g_sink.mode.store(layout);
    const auto layout_source = [] {
        mh4n::swapchain::LayoutRequest request;
        request.inputs.mode = g_sink.mode.load();
        request.inputs.top_width = g_sink.top_width.load();
        request.options.linear_filter = true;
        std::lock_guard lock(g_game.mutex);
        if (g_game.platform) {
            request.inputs.overlay = g_game.platform->Overlay();
        }
        return request;
    };
    using mh4n::swapchain::Target;
    const u32 w = static_cast<u32>(width), h = static_cast<u32>(height);
    auto presenter = mh4n::swapchain::Presenter::Create(
        *backend, offscreen ? Target::Offscreen(w, h) : Target::Window(backend_options.surface, w, h), layout_source);
    if (!presenter) {
        return Fail("the window's pictures: " + presenter.error());
    }
    if (const char* every = std::getenv("MH4U_DUMP"); every != nullptr && offscreen) {
        if (auto dump = (*presenter)->DumpTo(home + "/dump", static_cast<u32>(std::max(1, std::atoi(every)))); !dump) {
            return Fail("MH4U_DUMP: " + dump.error());
        }
    }
    g_sink.presenter = presenter->get();
    std::fprintf(stderr, "mh4u-rpi4: %s, %dx%d\n", SDL_GetCurrentVideoDriver(), width, height);

    // (the hooks draw the 3D picture in the window's shape)
    Port::Hooks::SetWindowSize(static_cast<u32>(width), static_cast<u32>(height));
    std::vector<std::string> args = {"mh4u", game, "--code", library, "--user", user, "--gpu", "native-display",
                                     "--input-source", "live", "--input-latch", "none", "--audio", "sdl",
                                     "--render-thread", "on", "--stall-pause", "100", "--frames", "4000000000",
                                     "--pipeline-dir", user + "/cache/pipelines"};
    args.insert(args.end(), argv + 5, argv + argc);

    auto pads = mh4n::app::MakeSdlGamepads();
    mh4n::app::InputMapper mapper(pads.get());
    App::Config config = App::Defaults();
    config.input_mode = "controller";  // (the mouse is the stylus)
    mapper.Configure(config);

    std::thread game_thread([args] {
        mh4n::SetHostThreadName("mh4u-game");
        g_status.store(RunGame(args));
        g_done.store(true);
    });

    const bool stats = std::getenv("MH4U_STATS") != nullptr;
    sl::TouchTracker touch;
    mh4n::InputState sent;
    bool select = false, start = false, ending = false;
    u64 held_since = 0, stats_at = SDL_GetTicks(), last_pass = SDL_GetTicks();
    u32 stats_frame = 0;
    u64 stats_presented = 0;
    while (!g_done.load()) {
        SDL_Event e;
        bool have = SDL_WaitEventTimeout(&e, 4);
        const u64 now = SDL_GetTicks();
        for (; have; have = SDL_PollEvent(&e)) {
            mapper.OnEvent(Translate(e));
            const auto at = [&](float x, float y) {
                return std::pair(static_cast<u32>(x < 0 ? 0 : x), static_cast<u32>(y < 0 ? 0 : y));
            };
            switch (e.type) {
            case SDL_EVENT_QUIT:
                ending = true;
                break;
            case SDL_EVENT_KEY_DOWN:
                ending = ending || e.key.scancode == SDL_SCANCODE_ESCAPE;
                break;
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
            case SDL_EVENT_GAMEPAD_BUTTON_UP:
                if (e.gbutton.button == SDL_GAMEPAD_BUTTON_BACK) {
                    select = e.gbutton.down;
                } else if (e.gbutton.button == SDL_GAMEPAD_BUTTON_START) {
                    start = e.gbutton.down;
                } else if (e.gbutton.button == SDL_GAMEPAD_BUTTON_RIGHT_STICK && e.gbutton.down) {
                    g_sink.mode.store(g_sink.mode.load() != sl::Mode::Side  ? sl::Mode::Side
                                      : layout != sl::Mode::Side ? layout
                                                                 : sl::Mode::Single);
                    (*presenter)->RequestRedraw();
                }
                held_since = select && start ? now : 0;
                break;
            case SDL_EVENT_MOUSE_BUTTON_DOWN: {
                const auto [x, y] = at(e.button.x, e.button.y);
                touch.Press((*presenter)->CurrentLayout(), x, y);
                break;
            }
            case SDL_EVENT_MOUSE_MOTION: {
                const auto [x, y] = at(e.motion.x, e.motion.y);
                touch.Move((*presenter)->CurrentLayout(), x, y);
                break;
            }
            case SDL_EVENT_MOUSE_BUTTON_UP:
                touch.Release();
                break;
            default:
                break;
            }
        }
        ending = ending || (held_since != 0 && now - held_since >= 1000);
        mapper.Tick(static_cast<double>(now) / 1000.0);
        const float seconds_passed = static_cast<float>(std::min<u64>(now - last_pass, 50)) / 1000.0f;
        last_pass = now;
        mh4n::InputState state = mapper.State();
        std::optional<mh4n::input_live::TouchPoint> point;
        if (const auto mouse = touch.Point()) {
            point = {static_cast<mh4n::u16>(mouse->x), static_cast<mh4n::u16>(mouse->y)};
        }
        const bool beside = g_sink.mode.load() == sl::Mode::Side;
        g_sink.pointer_shown.store(beside);
        if (beside) {  // (the right stick and ZR are the stylus: the game reads neither)
            constexpr float kFull = 156.0f, kScreensASecond = 0.6f;
            const float x = g_sink.pointer_x.load() + state.cstick_x / kFull * kScreensASecond * seconds_passed;
            const float y = g_sink.pointer_y.load() - state.cstick_y / kFull * kScreensASecond * seconds_passed * 4 / 3;
            g_sink.pointer_x.store(std::clamp(x, 0.0f, 0.999f));
            g_sink.pointer_y.store(std::clamp(y, 0.0f, 0.999f));
            if (state.zr && !point) {
                point = {static_cast<mh4n::u16>(g_sink.pointer_x.load() * 320), static_cast<mh4n::u16>(g_sink.pointer_y.load() * 240)};
            }
            state.cstick_x = state.cstick_y = 0;
            state.zr = false;
        }
        {
            std::lock_guard lock(g_game.mutex);
            if (g_game.input) {
                if (!(state == sent)) {
                    g_game.input->Set(state);
                    sent = state;
                }
                g_game.input->SetTouch(point);
            }
            if (ending && g_game.runtime != nullptr) {
                g_game.runtime->RequestExit(0, "the player left");
            }
        }
        if (stats && now - stats_at >= 5000) {
            const mh4n::swapchain::Stats s = (*presenter)->GetStats();
            const double seconds = static_cast<double>(now - stats_at) / 1000.0;
            const u32 frame = g_sink.game_frame.load();
            std::fprintf(stderr, "[stats] game %.1f fps, shown %.1f/s, published %llu, dropped %llu, frame %u, top %u\n",
                         (frame - stats_frame) / seconds, static_cast<double>(s.presented - stats_presented) / seconds,
                         static_cast<unsigned long long>(s.published), static_cast<unsigned long long>(s.dropped), frame,
                         g_sink.top_width.load());
            stats_at = now;
            stats_frame = frame;
            stats_presented = s.presented;
        }
    }
    game_thread.join();
    (*presenter)->Stop();
    g_sink.presenter = nullptr;
    presenter->reset();
    backend->reset();
    if (!offscreen) {
        SDL_Vulkan_DestroySurface(vk_instance, surface, nullptr);
    }
    instance->reset();
    if (window != nullptr) {
        SDL_DestroyWindow(window);
    }
    SDL_Quit();
    std::fprintf(stderr, "mh4u-rpi4: the game ended with status %d\n", g_status.load());
    // Everything is saved and closed here. The renderer's texture threads (mh4n-decode) wait for work for ever, and glibc
    // does not destroy a condition variable someone waits on: a plain return would hang in the static destructors.
    std::fflush(nullptr);
    std::_Exit(g_status.load());
}
