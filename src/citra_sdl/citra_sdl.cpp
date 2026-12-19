// Copyright Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the license.txt file included.

#include <algorithm>
#include <iostream>
#include <memory>
#include <regex>
#include <string>
#include <thread>

// This needs to be included before getopt.h because the latter #defines symbols used by it
#include "common/microprofile.h"

#include "citra_sdl/config.h"
#include "citra_sdl/emu_window/emu_window_sdl2.h"
#ifdef ENABLE_OPENGL
#include "citra_sdl/emu_window/emu_window_sdl2_gl.h"
#endif
#ifdef ENABLE_SOFTWARE_RENDERER
#include "citra_sdl/emu_window/emu_window_sdl2_sw.h"
#endif
#ifdef ENABLE_VULKAN
#include "citra_sdl/emu_window/emu_window_sdl2_vk.h"
#endif
#include "SDL_messagebox.h"
#include "citra_meta/common_strings.h"
#include "common/common_paths.h"
#include "common/file_util.h"
#include "common/logging/backend.h"
#include "common/logging/log.h"
#include "common/scm_rev.h"
#include "common/scope_exit.h"
#include "common/settings.h"
#include "common/string_util.h"
#include "core/core.h"
#include "core/dumping/backend.h"
#ifdef ENABLE_FFMPEG
#include "core/dumping/ffmpeg_backend.h"
#endif
#include "core/frontend/applets/default_applets.h"
#include "core/frontend/framebuffer_layout.h"
#include "core/hle/service/am/am.h"
#include "core/hle/service/cfg/cfg.h"
#include "core/loader/loader.h"
#include "core/movie.h"
#include "input_common/main.h"
#include "network/network.h"
#include "video_core/gpu.h"
#include "video_core/renderer_base.h"
#include "video_core/renderer_opengl/gl_shader_manager.h"

#ifdef __unix__
#include "common/linux/gamemode.h"
#endif

#undef _UNICODE
#include <chrono>
#include <SDL.h>
#include <atomic>
#include <getopt.h>
#include "citra_sdl/gv_xbox.h"
#include "citra_sdl/gv_carry.h"
#ifdef GV_MENU
#include "citra_sdl/gv_menu.h"
#endif
#ifndef _MSC_VER
#include <unistd.h>
#endif

#ifdef _WIN32
// windows.h needs to be included before shellapi.h
#include <windows.h>

#include <shellapi.h>
#endif

static void ShowCommandOutput(std::string title, std::string message) {
#ifdef _WIN32
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, title.c_str(), message.c_str(), NULL);
#else
    std::cout << message << std::endl;
#endif
}

static void PrintHelp(const char* argv0) {
    ShowCommandOutput("Help", fmt::format(Common::help_string, argv0));
}

static void OnStateChanged(const Network::RoomMember::State& state) {
    switch (state) {
    case Network::RoomMember::State::Idle:
        LOG_DEBUG(Network, "Network is idle");
        break;
    case Network::RoomMember::State::Joining:
        LOG_DEBUG(Network, "Connection sequence to room started");
        break;
    case Network::RoomMember::State::Joined:
        LOG_DEBUG(Network, "Successfully joined to the room");
        break;
    case Network::RoomMember::State::Moderator:
        LOG_DEBUG(Network, "Successfully joined the room as a moderator");
        break;
    default:
        break;
    }
}

static void OnNetworkError(const Network::RoomMember::Error& error) {
    switch (error) {
    case Network::RoomMember::Error::LostConnection:
        LOG_DEBUG(Network, "Lost connection to the room");
        break;
    case Network::RoomMember::Error::CouldNotConnect:
        LOG_ERROR(Network, "Error: Could not connect");
        std::exit(1);
        break;
    case Network::RoomMember::Error::NameCollision:
        LOG_ERROR(
            Network,
            "You tried to use the same nickname as another user that is connected to the Room");
        std::exit(1);
        break;
    case Network::RoomMember::Error::MacCollision:
        LOG_ERROR(Network, "You tried to use the same MAC-Address as another user that is "
                           "connected to the Room");
        std::exit(1);
        break;
    case Network::RoomMember::Error::ConsoleIdCollision:
        LOG_ERROR(Network, "Your Console ID conflicted with someone else in the Room");
        std::exit(1);
        break;
    case Network::RoomMember::Error::WrongPassword:
        LOG_ERROR(Network, "Room replied with: Wrong password");
        std::exit(1);
        break;
    case Network::RoomMember::Error::WrongVersion:
        LOG_ERROR(Network,
                  "You are using a different version than the room you are trying to connect to");
        std::exit(1);
        break;
    case Network::RoomMember::Error::RoomIsFull:
        LOG_ERROR(Network, "The room is full");
        std::exit(1);
        break;
    case Network::RoomMember::Error::HostKicked:
        LOG_ERROR(Network, "You have been kicked by the host");
        break;
    case Network::RoomMember::Error::HostBanned:
        LOG_ERROR(Network, "You have been banned by the host");
        break;
    default:
        LOG_ERROR(Network, "Unknown network error: {}", error);
        break;
    }
}

static void OnMessageReceived(const Network::ChatEntry& msg) {
    std::cout << std::endl << msg.nickname << ": " << msg.message << std::endl << std::endl;
}

static void OnStatusMessageReceived(const Network::StatusMessageEntry& msg) {
    std::string message;
    switch (msg.type) {
    case Network::IdMemberJoin:
        message = fmt::format("{} has joined", msg.nickname);
        break;
    case Network::IdMemberLeave:
        message = fmt::format("{} has left", msg.nickname);
        break;
    case Network::IdMemberKicked:
        message = fmt::format("{} has been kicked", msg.nickname);
        break;
    case Network::IdMemberBanned:
        message = fmt::format("{} has been banned", msg.nickname);
        break;
    case Network::IdAddressUnbanned:
        message = fmt::format("{} has been unbanned", msg.nickname);
        break;
    }
    if (!message.empty())
        std::cout << std::endl << "* " << message << std::endl << std::endl;
}

/// Application entry point
namespace InputCommon::SDL {
extern std::atomic<u32> g_gv_held_buttons; // sdl_impl.cpp
extern std::atomic<u32> g_gv_fake_buttons;
extern std::atomic<bool> g_gv_wait_release;
} // namespace InputCommon::SDL

// Builds what the game used before, so it does not pause for it while playing: the shaders from Azahar's list, then
// (Xbox) the console's pipelines from our Mesa's list, behind a progress screen. B skips the rest.
static void GvPrepareGame(EmuWindow_SDL2& window, Core::System& system, u64 program_id, std::atomic_bool& stop_run) {
    using Clock = std::chrono::steady_clock;
    const auto ms_since = [](Clock::time_point t) {
        return std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t).count()) + " ms";
    };
    const auto skip = [] {
        return ((InputCommon::SDL::g_gv_held_buttons.load() | InputCommon::SDL::g_gv_fake_buttons.load()) &
                (1u << SDL_CONTROLLER_BUTTON_B)) != 0;
    };
    const bool xbox = gv::IsXboxApp();
    auto start = Clock::now();
    auto shown = start;
    std::size_t built = 0;
    system.GPU().Renderer().Rasterizer()->LoadDefaultDiskResources(
        stop_run, [&](VideoCore::LoadCallbackStage stage, std::size_t value, std::size_t total, const std::string&) {
            if (stage != VideoCore::LoadCallbackStage::Build) {
                return;
            }
            built = value;
            if (xbox && total && Clock::now() - shown > std::chrono::milliseconds(50)) {
                shown = Clock::now();
                window.GvShowLoading(0.15f * static_cast<float>(value) / static_cast<float>(total));
            }
        });
    gv::Log("run: shaders built before the start: " + std::to_string(built) + " in " + ms_since(start));

#ifdef _WIN32
    if (!xbox || program_id == 0 || !Settings::values.use_disk_shader_cache) {
        return;
    }
    using Prebuild = int (*)(const wchar_t*, int, int (*)(int, int, void*), void*);
    const HMODULE mesa = GetModuleHandleW(L"libgallium_wgl.dll");
    const auto prebuild = mesa ? reinterpret_cast<Prebuild>(::GetProcAddress(mesa, "gv_d3d12_prebuild")) : nullptr;
    if (!prebuild) {
        gv::Log("run: this Mesa has no pipeline list");
        return;
    }
    const std::string dir = FileUtil::GetUserPath(FileUtil::UserPath::ShaderDir) + "opengl" DIR_SEP "pipelines";
    FileUtil::CreateFullPath(dir + DIR_SEP);
    // another version of the shader code makes other shaders: its list would only cost time
    const std::string path =
        fmt::format("{}" DIR_SEP "{:016X}-{:.8}.bin", dir, program_id, Common::g_shader_cache_version);
    struct Progress {
        std::atomic_int done{0}, total{0};
        std::atomic_bool stop{false}, finished{false};
    } progress;
    int threads = 4; // the game is not running yet; one core stays free for this screen
    if (FILE* f = fopen((gv::LocalDir() + "gvtest_threads.txt").c_str(), "r")) {
        if (fscanf(f, "%d", &threads) != 1) { // TEST
            threads = 4;
        }
        fclose(f);
    }
    start = Clock::now();
    int made = 0;
    std::thread worker([&] {
        made = prebuild(
            Common::UTF8ToUTF16W(path).c_str(), threads,
            [](int done, int total, void* user) {
                auto* p = static_cast<Progress*>(user);
                p->done = done;
                p->total = total;
                return p->stop ? 0 : 1;
            },
            &progress);
        progress.finished = true;
    });
    while (!progress.finished) {
        window.PollEvents();
        if (!progress.stop && (skip() || !window.IsOpen())) {
            progress.stop = true;
            gv::Log("run: Preparing Game skipped");
        }
        if (progress.total > 0) {
            window.GvShowLoading(0.15f + 0.85f * static_cast<float>(progress.done) /
                                             static_cast<float>(progress.total));
        }
        SDL_Delay(16);
    }
    worker.join();
    gv::Log("run: pipelines built before the start: " + std::to_string(made) + " of " +
            std::to_string(progress.total.load()) + " in " + ms_since(start) + ", " + std::to_string(threads) +
            " threads");
#endif
}

#ifdef GV_MENU
std::string GvGameFromLink(const std::string& link); // citra_meta/main.cpp

// A change made in the menu, kept for the next start too
static void GvChangeSetting(gv::menu::Choice choice, int step) {
    const auto next = [step](int now, int count) { return (now + step + count) % count; };
    auto& v = Settings::values;
    switch (choice) {
    case gv::menu::Choice::Resolution: {
        constexpr int most = 4;
        const int now = std::clamp(static_cast<int>(v.resolution_factor.GetValue()), 1, most);
        v.resolution_factor = static_cast<u32>(next(now - 1, most) + 1);
        gv::SaveSetting("Renderer", "resolution_factor", std::to_string(v.resolution_factor.GetValue()));
        break;
    }
    case gv::menu::Choice::Filter: {
        const int filter = next(static_cast<int>(v.texture_filter.GetValue()), 6);
        v.texture_filter = static_cast<Settings::TextureFilter>(filter);
        gv::SaveSetting("Renderer", "texture_filter", std::to_string(filter));
        break;
    }
    case gv::menu::Choice::Textures:
        v.custom_textures = !v.custom_textures.GetValue();
        gv::SaveSetting("Utility", "custom_textures", v.custom_textures.GetValue() ? "1" : "0");
        break;
    case gv::menu::Choice::SwapScreens:
        v.swap_screen = !v.swap_screen.GetValue();
        gv::SaveSetting("Layout", "swap_screen", v.swap_screen.GetValue() ? "1" : "0");
        break;
    case gv::menu::Choice::Layout: {
        using L = Settings::LayoutOption;
        const L order[] = {L::Default, L::SingleScreen, L::LargeScreen, L::SideScreen, L::HybridScreen};
        const int count = static_cast<int>(std::size(order));
        const auto at = std::find(std::begin(order), std::end(order), v.layout_option.GetValue());
        const int now = at == std::end(order) ? 0 : static_cast<int>(at - std::begin(order));
        v.layout_option = order[next(now, count)];
        gv::SaveSetting("Layout", "layout_option", std::to_string(static_cast<int>(v.layout_option.GetValue())));
        break;
    }
    default:
        return;
    }
    Core::System::GetInstance().ApplySettings();
}

// A menu page with no game running, until something other than a setting is chosen (None: the app closes, or
// Game Vault started a game meanwhile: `link_game`)
static gv::menu::Choice GvRunPage(EmuWindow_SDL2& window, gv::menu::Page page, std::string* link_game) {
    const auto link = [] {
        const char* uri = SDL_GetHint("SDL_WINRT_ACTIVATION_URI");
        return std::string(uri ? uri : "");
    };
    const std::string first_link = link();
    gv::menu::Open(page);
    auto chosen = gv::menu::Choice::None;
    while (window.IsOpen() && chosen == gv::menu::Choice::None) {
        window.PollEvents();
        gv::menu::Input(InputCommon::SDL::g_gv_held_buttons.load() | InputCommon::SDL::g_gv_fake_buttons.load());
        window.GvShowMenu();
        int step = 1;
        const auto choice = gv::menu::TakeChoice(step);
        switch (choice) {
        case gv::menu::Choice::OpenGameVault:
            // stays open behind Game Vault: the game picked there starts right here
            gv::Log("start screen: Open Game Vault");
            SDL_OpenURL("gamevault:");
            break;
        case gv::menu::Choice::OldSave:
        case gv::menu::Choice::CurrentSave:
            chosen = choice;
            break;
        default:
            GvChangeSetting(choice, step);
            break;
        }
        if (link_game && link() != first_link) {
            *link_game = GvGameFromLink(link());
            if (!link_game->empty()) {
                gv::Log("start screen: Game Vault started " + *link_game);
                break;
            }
        }
        SDL_Delay(16);
    }
    gv::menu::Close();
    return chosen;
}
#endif

int LaunchSdlFrontend(int argc, char** argv) {
    Common::Log::Initialize();
    Common::Log::SetColorConsoleBackendEnabled(true);
    Common::Log::Start();
    SdlConfig config;
    if (gv::IsXboxApp()) {
        // Game Vault (Xbox): OpenGL through our Mesa (D3D12) with hardware shaders. The driver has no program
        // binaries, so the shader cache keeps only the list of a game's shaders and builds them before it starts
        Settings::values.graphics_api = Settings::GraphicsAPI::OpenGL;
        Settings::values.use_hw_shader = true;
        if (FILE* f = fopen((gv::LocalDir() + "gvtest_noshader.txt").c_str(), "r")) {
            fclose(f);
            Settings::values.use_hw_shader = false; // TEST
            gv::Log("settings: TEST hardware shaders off");
        }
        if (FILE* f = fopen((gv::LocalDir() + "gvtest_nomul.txt").c_str(), "r")) {
            fclose(f);
            Settings::values.shaders_accurate_mul = false; // TEST
            gv::Log("settings: TEST accurate multiplication off");
        }
        Settings::values.use_disk_shader_cache = true;
        if (FILE* f = fopen((gv::LocalDir() + "gvtest_nocache.txt").c_str(), "r")) {
            fclose(f);
            Settings::values.use_disk_shader_cache = false; // TEST
        }
        gv::Log(std::string("settings: OpenGL, hardware shaders, shader list ") +
                (Settings::values.use_disk_shader_cache ? "on" : "off (test)"));
    }
    int option_index = 0;
    bool use_gdbstub = Settings::values.use_gdbstub.GetValue();
    u32 gdb_port = static_cast<u32>(Settings::values.gdbstub_port.GetValue());
    std::string movie_record;
    std::string movie_record_author;
    std::string movie_play;
    std::string dump_video;

    char* endarg;
#ifdef _WIN32
    int argc_w;
    auto argv_w = CommandLineToArgvW(GetCommandLineW(), &argc_w);

    if (argv_w == nullptr) {
        LOG_CRITICAL(Frontend, "Failed to get command line arguments");
        return -1;
    }
#endif
    std::string filepath;

    bool use_multiplayer = false;
    bool fullscreen = false;
    std::string nickname{};
    std::string password{};
    std::string address{};
    u16 port = Network::DefaultRoomPort;

    static struct option long_options[] = {
        {"dump-video", required_argument, 0, 'd'},
        {"fullscreen", no_argument, 0, 'f'},
        {"gdbport", required_argument, 0, 'g'},
        {"help", no_argument, 0, 'h'},
        {"install", required_argument, 0, 'i'},
        {"movie-play", required_argument, 0, 'p'},
        {"movie-record", required_argument, 0, 'r'},
        {"movie-record-author", required_argument, 0, 'a'},
        {"multiplayer", required_argument, 0, 'm'},
        {"version", no_argument, 0, 'v'},
        {"windowed", no_argument, 0, 'w'},
        {0, 0, 0, 0},
    };

    while (optind < argc) {
        int arg = getopt_long(argc, argv, "d:fg:hi:p:r:a:m:nvw", long_options, &option_index);
        if (arg != -1) {
            switch (static_cast<char>(arg)) {
            case 'd':
                dump_video = optarg;
                break;
            case 'f':
                fullscreen = true;
                LOG_INFO(Frontend, "Starting in fullscreen mode...");
                break;
            case 'g':
                errno = 0;
                gdb_port = strtoul(optarg, &endarg, 0);
                use_gdbstub = true;
                if (endarg == optarg)
                    errno = EINVAL;
                if (errno != 0) {
                    perror("--gdbport");
                    return 1;
                }
                break;
            case 'h':
                PrintHelp(argv[0]);
                return 0;
            case 'i': {
                const auto cia_progress = [](std::size_t written, std::size_t total) {
                    LOG_INFO(Frontend, "{:02d}%", (written * 100 / total));
                };
                if (Service::AM::InstallCIA(std::string(optarg), cia_progress) !=
                    Service::AM::InstallStatus::Success)
                    errno = EINVAL;
                if (errno != 0)
                    return 1;
                break;
            }
            case 'p':
                movie_play = optarg;
                break;
            case 'r':
                movie_record = optarg;
                break;
            case 'a':
                movie_record_author = optarg;
                break;
            case 'm': {
                use_multiplayer = true;
                const std::string str_arg(optarg);
                // regex to check if the format is nickname:password@ip:port
                // with optional :password
                const std::regex re("^([^:]+)(?::(.+))?@([^:]+)(?::([0-9]+))?$");
                if (!std::regex_match(str_arg, re)) {
                    std::cout << "Wrong format for option --multiplayer\n";
                    PrintHelp(argv[0]);
                    return 0;
                }

                std::smatch match;
                std::regex_search(str_arg, match, re);
                ASSERT(match.size() == 5);
                nickname = match[1];
                password = match[2];
                address = match[3];
                if (!match[4].str().empty())
                    port = std::stoi(match[4]);
                std::regex nickname_re("^[a-zA-Z0-9._\\- ]+$");
                if (!std::regex_match(nickname, nickname_re)) {
                    std::cout
                        << "Nickname is not valid. Must be 4 to 20 alphanumeric characters.\n";
                    return 0;
                }
                if (address.empty()) {
                    std::cout << "Address to room must not be empty.\n";
                    return 0;
                }
                break;
            }
            case 'v':
                const std::string version_string =
                    std::string("Azahar ") + Common::g_build_fullname;
                ShowCommandOutput("Version", version_string);
                return 0;
            }
        } else {
#ifdef _WIN32
            // Game Vault (Xbox): the path comes from Game Vault's link (argv), not the process command line
            filepath = gv::IsXboxApp() ? std::string(argv[optind]) : Common::UTF16ToUTF8(argv_w[optind]);
#else
            filepath = argv[optind];
#endif
            optind++;
        }
    }

#ifdef _WIN32
    LocalFree(argv_w);
#endif

    MicroProfileOnThreadCreate("EmuThread");
    SCOPE_EXIT({ MicroProfileShutdown(); });

#ifdef GV_MENU
    const bool gv_start_screen = gv::IsXboxApp(); // opened from its own tile: the start screen, below
#else
    const bool gv_start_screen = false;
#endif
    if (filepath.empty() && !gv_start_screen) {
        LOG_CRITICAL(Frontend, "Failed to load ROM: No ROM specified");
        return -1;
    }

    if (!movie_record.empty() && !movie_play.empty()) {
        LOG_CRITICAL(Frontend, "Cannot both play and record a movie");
        return -1;
    }

    auto& system = Core::System::GetInstance();
    auto& movie = system.Movie();

    if (!movie_record.empty()) {
        movie.PrepareForRecording();
    }
    if (!movie_play.empty()) {
        movie.PrepareForPlayback(movie_play);
    }

    // Apply the command line arguments
    Settings::values.gdbstub_port = gdb_port;
    Settings::values.use_gdbstub = use_gdbstub;
    system.ApplySettings();

    // Register frontend applets
    Frontend::RegisterDefaultApplets(system);

    EmuWindow_SDL2::InitializeSDL2();

    const auto create_emu_window = [&](bool fullscreen,
                                       bool is_secondary) -> std::unique_ptr<EmuWindow_SDL2> {
        const auto graphics_api = Settings::values.graphics_api.GetValue();
        switch (graphics_api) {
#ifdef ENABLE_OPENGL
        case Settings::GraphicsAPI::OpenGL:
            return std::make_unique<EmuWindow_SDL2_GL>(system, fullscreen, is_secondary);
#endif
#ifdef ENABLE_VULKAN
        case Settings::GraphicsAPI::Vulkan:
            return std::make_unique<EmuWindow_SDL2_VK>(system, fullscreen, is_secondary);
#endif
#ifdef ENABLE_SOFTWARE_RENDERER
        case Settings::GraphicsAPI::Software:
            return std::make_unique<EmuWindow_SDL2_SW>(system, fullscreen, is_secondary);
#endif
        default:
            LOG_CRITICAL(
                Frontend,
                "Unknown or unsupported graphics API {}, falling back to available default",
                graphics_api);
#ifdef ENABLE_OPENGL
            return std::make_unique<EmuWindow_SDL2_GL>(system, fullscreen, is_secondary);
#elif ENABLE_VULKAN
            return std::make_unique<EmuWindow_SDL2_VK>(system, fullscreen, is_secondary);
#elif ENABLE_SOFTWARE_RENDERER
            return std::make_unique<EmuWindow_SDL2_SW>(system, fullscreen, is_secondary);
#else
            // TODO: Add a null renderer backend for this, perhaps.
#error "At least one renderer must be enabled."
#endif
        }
    };

    gv::Log("run: making the window");
    const auto emu_window{create_emu_window(fullscreen, false)};
    gv::Log("run: window made");
    const bool use_secondary_window{
        Settings::values.layout_option.GetValue() == Settings::LayoutOption::SeparateWindows &&
        Settings::values.graphics_api.GetValue() != Settings::GraphicsAPI::Software};
    const auto secondary_window = use_secondary_window ? create_emu_window(false, true) : nullptr;

    const auto scope = emu_window->Acquire();
#ifdef GV_MENU
    if (gv::IsXboxApp()) {
        const auto copying = [&] {
            static auto next = std::chrono::steady_clock::now();
            if (std::chrono::steady_clock::now() >= next) {
                next = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
                emu_window->PollEvents();
                emu_window->GvShowLoading(-1.0f, "Moving Your Saves", "This happens once.");
            }
        };
        gv::CarrySaves(copying);
        if (filepath.empty()) {
            gv::Log("run: start screen");
            GvRunPage(*emu_window, gv::menu::Page::Start, &filepath);
            if (filepath.empty()) {
                Network::Shutdown();
                InputCommon::Shutdown();
                return 0;
            }
        }
        u64 title_id = 0;
        if (const auto loader = Loader::GetLoader(filepath)) {
            loader->ReadProgramId(title_id);
        }
        std::string old_day, our_day;
        if (gv::TwoSaves(title_id, old_day, our_day)) {
            gv::menu::SetSaveDays(old_day, our_day);
            const auto choice = GvRunPage(*emu_window, gv::menu::Page::Saves, nullptr);
            if (choice != gv::menu::Choice::None) {
                gv::ChooseSave(title_id, choice == gv::menu::Choice::OldSave, copying);
            }
        }
        if (title_id) {
            gv::menu::SetTexturesFolder(fmt::format("Packs go in load\\textures\\{:016X}", title_id));
        }
    }
#endif
    gv::Log("run: loading the game");

    LOG_INFO(Frontend, "Azahar Version: {} | {}-{}", Common::g_build_fullname, Common::g_scm_branch,
             Common::g_scm_desc);
    Settings::LogSettings();

    const Core::System::ResultStatus load_result{
        system.Load(*emu_window, filepath, secondary_window.get())};

    gv::Log("run: game load result " + std::to_string(static_cast<int>(load_result)) + " " +
            system.GetStatusDetails());
    if (load_result != Core::System::ResultStatus::Success) {
        // Game Vault reads this line from games\logs\3DS (Azahar).log to tell the player why the game did not start
        const char* why =
            load_result == Core::System::ResultStatus::ErrorLoader_ErrorEncrypted
                ? "The title is encrypted. Azahar cannot boot encrypted dumps."
            : load_result == Core::System::ResultStatus::ErrorSystemMode
                ? "Could not determine the system mode."
                : "Unsupported or unreadable file.";
        LOG_CRITICAL(Frontend, "Boot failed for {}: {}", filepath, why);
        gv::Log(std::string("Boot failed: ") + why);
        Common::Log::Stop(); // written out before the app closes
    }
    switch (load_result) {
    case Core::System::ResultStatus::ErrorGetLoader:
        LOG_CRITICAL(Frontend, "Failed to obtain loader for {}!", filepath);
        return -1;
    case Core::System::ResultStatus::ErrorLoader:
        LOG_CRITICAL(Frontend, "Failed to load ROM!");
        return -1;
    case Core::System::ResultStatus::ErrorLoader_ErrorEncrypted:
        LOG_CRITICAL(Frontend,
                     "The application that you are trying to load must be decrypted before "
                     "being used with Azahar. \n\n For more information on dumping and "
                     "decrypting applications, please refer to: "
                     "https://web.archive.org/web/20240304210021/https://citra-emu.org/"
                     "wiki/dumping-game-cartridges/");
        return -1;
    case Core::System::ResultStatus::ErrorLoader_ErrorInvalidFormat:
        LOG_CRITICAL(Frontend, "Error while loading ROM: The ROM format is not supported.");
        return -1;
    case Core::System::ResultStatus::ErrorNotInitialized:
        LOG_CRITICAL(Frontend, "CPUCore not initialized");
        return -1;
    case Core::System::ResultStatus::ErrorSystemMode:
        LOG_CRITICAL(Frontend, "Failed to determine system mode!");
        return -1;
    case Core::System::ResultStatus::Success:
        break; // Expected case
    default:
        LOG_ERROR(Frontend, "Error while loading ROM: {}", system.GetStatusDetails());
        break;
    }

    if (use_multiplayer) {
        if (auto member = Network::GetRoomMember().lock()) {
            member->BindOnChatMessageRecieved(OnMessageReceived);
            member->BindOnStatusMessageReceived(OnStatusMessageReceived);
            member->BindOnStateChanged(OnStateChanged);
            member->BindOnError(OnNetworkError);
            LOG_DEBUG(Network, "Start connection to {}:{} with nickname {}", address, port,
                      nickname);
            member->Join(nickname, Service::CFG::GetConsoleIdHash(system), address.c_str(), port, 0,
                         Network::NoPreferredMac, password);
        } else {
            LOG_ERROR(Network, "Could not access RoomMember");
            return 0;
        }
    }

    if (!movie_play.empty()) {
        auto metadata = movie.GetMovieMetadata(movie_play);
        LOG_INFO(Movie, "Author: {}", metadata.author);
        LOG_INFO(Movie, "Rerecord count: {}", metadata.rerecord_count);
        LOG_INFO(Movie, "Input count: {}", metadata.input_count);
        movie.StartPlayback(movie_play);
    }
    if (!movie_record.empty()) {
        movie.StartRecording(movie_record, movie_record_author);
    }
#ifdef ENABLE_FFMPEG
    if (!dump_video.empty() && DynamicLibrary::FFmpeg::LoadFFmpeg()) {
        auto& renderer = system.GPU().Renderer();
        const auto layout{
            Layout::FrameLayoutFromResolutionScale(renderer.GetResolutionScaleFactor())};
        auto dumper = std::make_shared<VideoDumper::FFmpegBackend>(renderer);
        if (dumper->StartDumping(dump_video, layout)) {
            system.RegisterVideoDumper(dumper);
        }
    }
#endif

#ifdef __unix__
    Common::Linux::StartGamemode();
#endif

    std::thread main_render_thread([&emu_window] { emu_window->Present(); });
    std::thread secondary_render_thread([&secondary_window] {
        if (secondary_window) {
            secondary_window->Present();
        }
    });

    u64 program_id{};
    system.GetAppLoader().ReadProgramId(program_id);
    system.GPU().ApplyPerProgramSettings(program_id);

    gv::Log("run: present thread started, loading shaders");
    std::atomic_bool stop_run;
    GvPrepareGame(*emu_window, system, program_id, stop_run);

    const auto secondary_is_open = [&secondary_window] {
        // if the secondary window isn't created, it shouldn't affect the main loop
        return secondary_window ? secondary_window->IsOpen() : true;
    };
    gv::Log("run: main loop");
    u64 gv_frames = 0;
    while (emu_window->IsOpen() && secondary_is_open()) {
        static double s_gv_run_ms = 0, s_gv_show_ms = 0;
        static u64 s_gv_loops = 0, s_gv_shown = 0;
#ifdef GV_MENU
        if (gv::IsXboxApp()) {
            const u32 held_now =
                InputCommon::SDL::g_gv_held_buttons.load() | InputCommon::SDL::g_gv_fake_buttons.load();
            gv::menu::Input(held_now);
            if (!gv::menu::IsOpen() && held_now == 0) {
                InputCommon::SDL::g_gv_wait_release = false;
            }
            if (gv::menu::IsOpen()) {
                InputCommon::SDL::g_gv_wait_release = true;
                // paused: the menu reads the controller and draws over the last picture; the game does not run
                emu_window->PollEvents();
                emu_window->GvPresentOnMainThread();
                int step = 1;
                switch (const auto choice = gv::menu::TakeChoice(step)) {
                case gv::menu::Choice::QuickSave:
                    system.SendSignal(Core::System::Signal::Save, 0); // slot 0: Quick Save, as in 2126.x
                    gv::Log("menu: quick save");
                    break;
                case gv::menu::Choice::QuickLoad:
                    system.SendSignal(Core::System::Signal::Load, 0);
                    gv::Log("menu: quick load");
                    break;
                case gv::menu::Choice::Quit:
                    gv::Log("menu: Quit to Game Vault");
                    emu_window->RequestClose();
                    break;
                default:
                    GvChangeSetting(choice, step);
                    break;
                }
                SDL_Delay(16);
                continue;
            }
        }
#endif
        const auto t0 = std::chrono::steady_clock::now();
        const auto result = system.RunLoop();
        const auto t1 = std::chrono::steady_clock::now();
        if (gv::IsXboxApp()) {
            // Menu + LB + RB held 2 seconds: back to Game Vault (the same combo in every Game Vault emulator); the
            // app closes and SDL opens Game Vault's launchOnExit link
            static std::chrono::steady_clock::time_point s_gv_combo_since{};
            constexpr u32 combo = (1u << SDL_CONTROLLER_BUTTON_START) | (1u << SDL_CONTROLLER_BUTTON_LEFTSHOULDER) |
                                  (1u << SDL_CONTROLLER_BUTTON_RIGHTSHOULDER);
            const u32 held = InputCommon::SDL::g_gv_held_buttons.load() | InputCommon::SDL::g_gv_fake_buttons.load();
            if ((held & combo) == combo) {
                if (s_gv_combo_since == std::chrono::steady_clock::time_point{}) {
                    s_gv_combo_since = t1;
                } else if (t1 - s_gv_combo_since >= std::chrono::seconds(2)) {
                    gv::Log("Game Vault: Menu + LB + RB held 2 s, back to Game Vault");
                    emu_window->RequestClose();
                    s_gv_combo_since = {};
                }
            } else {
                s_gv_combo_since = {};
            }
        }
        if (gv::IsXboxApp()) {
            // Game Vault (Xbox): frames go to the TV from this (the window's) thread
            s_gv_shown += emu_window->GvPresentOnMainThread() ? 1 : 0;
        }
        const double gv_loop_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        s_gv_run_ms += gv_loop_ms;
        // pauses the player can see, and the shaders built meanwhile
        static u64 s_gv_pauses = 0;
        static double s_gv_pause_ms = 0, s_gv_pause_max = 0;
        if (gv_loop_ms > 50) {
            s_gv_pauses++;
            s_gv_pause_ms += gv_loop_ms;
            s_gv_pause_max = std::max(s_gv_pause_max, gv_loop_ms);
        }
        s_gv_show_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count();
        s_gv_loops++;
        if (gv::IsXboxApp()) {
            // Game Vault (Xbox): speed line every 5 seconds
            static auto s_gv_next = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            if (++gv_frames <= 2 || std::chrono::steady_clock::now() >= s_gv_next) {
                s_gv_next = std::chrono::steady_clock::now() + std::chrono::seconds(5);
                const auto stats = system.GetAndResetPerfStats();
                gv::Log("speed: game " + std::to_string(static_cast<int>(stats.game_fps)) + " fps, system " +
                        std::to_string(static_cast<int>(stats.system_fps)) + " fps, " +
                        std::to_string(static_cast<int>(stats.emulation_speed * 100)) + "% (result " +
                        std::to_string(static_cast<int>(result)) + "), " + std::to_string(s_gv_loops) +
                        " loops: game " + std::to_string(static_cast<int>(s_gv_run_ms)) + " ms, picture " +
                        std::to_string(static_cast<int>(s_gv_show_ms)) + " ms, " + std::to_string(s_gv_shown) +
                        " shown; pauses over 50 ms: " + std::to_string(s_gv_pauses) + ", " +
                        std::to_string(static_cast<int>(s_gv_pause_ms)) + " ms, longest " +
                        std::to_string(static_cast<int>(s_gv_pause_max)) + " ms; new shaders " +
                        std::to_string(OpenGL::g_gv_shader_stats.count) + " in " +
                        std::to_string(static_cast<int>(OpenGL::g_gv_shader_stats.ms)) + " ms");
                s_gv_pauses = 0;
                s_gv_pause_ms = s_gv_pause_max = 0;
                OpenGL::g_gv_shader_stats = {};
                s_gv_run_ms = s_gv_show_ms = 0;
                s_gv_loops = s_gv_shown = 0;
            }
        }

        switch (result) {
        case Core::System::ResultStatus::ShutdownRequested:
            emu_window->RequestClose();
            break;
        case Core::System::ResultStatus::Success:
            break;
        default:
            LOG_ERROR(Frontend, "Error in main run loop: {}", result, system.GetStatusDetails());
            break;
        }
    }
    emu_window->RequestClose();
    if (secondary_window) {
        secondary_window->RequestClose();
    }
    main_render_thread.join();
    secondary_render_thread.join();

    movie.Shutdown();

#ifdef ENABLE_FFMPEG
    auto video_dumper = system.GetVideoDumper();
    if (video_dumper && video_dumper->IsDumping()) {
        video_dumper->StopDumping();
    }
#endif

    Network::Shutdown();
    InputCommon::Shutdown();

    system.Shutdown();

#ifdef __unix__
    Common::Linux::StopGamemode();
#endif

    return 0;
}
