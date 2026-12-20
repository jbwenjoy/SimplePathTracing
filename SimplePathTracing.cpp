#include <glad/glad.h>
#include <GLFW/glfw3.h>
#include "renderer.h"

#include <array>
#include <charconv>
#include <chrono>
#include <iomanip>
#include <memory>
#include <sstream>
#include <string_view>
#include <utility>

namespace {
struct Options {
    int width = 1920, height = 1080, depth = 5, samples = 0;
    bool direct = true, denoise = true;
    std::string output;
};

Options parse(int argc, char** argv) {
    Options opt;
    for (int i = 1; i < argc; ++i) {
        const std::string_view key = argv[i];
        auto value = [&]() -> std::string_view {
            if (++i == argc) throw std::runtime_error("Missing value for " + std::string(key));
            return argv[i];
        };
        auto number = [&](int limit) {
            auto str = value();
            int n = 0;
            auto [ptr, err] = std::from_chars(str.data(), str.data() + str.size(), n);
            if (err != std::errc{} || ptr != str.data() + str.size() || n < 1 || n > limit)
                throw std::runtime_error(std::string(key) + " must be in [1, " + std::to_string(limit) + "]");
            return n;
        };
        if (key == "--width") opt.width = number(8192);
        else if (key == "--height") opt.height = number(8192);
        else if (key == "--depth") opt.depth = number(64);
        else if (key == "--samples") opt.samples = number(1000000);
        else if (key == "--output") opt.output = value();
        else if (key == "--no-denoise") opt.denoise = false;
        else if (key == "--no-direct") opt.direct = false;
        else throw std::runtime_error("Unknown option: " + std::string(key));
    }
    if (!opt.output.empty() && !opt.samples) throw std::runtime_error("--output requires --samples");
    return opt;
}

void batch(Renderer& renderer, const Options& opt) {
    Camera camera;
    renderer.accumulate(camera, opt.depth, opt.direct, 4);
    renderer.compose(opt.denoise, 0);
    glFinish();
    renderer.reset();
    const double start = glfwGetTime();
    renderer.accumulate(camera, opt.depth, opt.direct, opt.samples);
    glFinish();
    const double seconds = glfwGetTime() - start;
    renderer.compose(opt.denoise, 0);
    glFinish();
    const double post = glfwGetTime() - start - seconds;
    const double mean = renderer.meanRadiance();
    std::cout << std::fixed << std::setprecision(4)
              << opt.width << 'x' << opt.height << " depth=" << opt.depth
              << " direct=" << opt.direct << " denoise=" << opt.denoise
              << " samples=" << opt.samples << " trace_ms=" << seconds * 1000
              << " ms/spp=" << seconds * 1000 / opt.samples
              << " post_ms=" << post * 1000 << " mean=" << mean << '\n';
    if (!opt.output.empty()) renderer.save(opt.output);
}

void interactive(GLFWwindow* window, Renderer& renderer, Options opt) {
    Camera camera;
    bool paused = false;
    float exposure = 0;
    double previous = glfwGetTime(), lastTitle = previous;
    int frames = 0, perFrame = 1;
    unsigned pauseAt = 2048;
    std::array<bool, GLFW_KEY_LAST + 1> held{};
    auto pressed = [&](int key) {
        bool down = glfwGetKey(window, key) == GLFW_PRESS;
        return !std::exchange(held[key], down) && down;
    };
    std::cout << "WASD/QE move | arrows look | R reset | N denoise | L direct lighting\n"
                 "Space pause | +/- exposure | P save PNG | Esc exit\n";
    glfwSwapInterval(1);
    glfwSetInputMode(window, GLFW_STICKY_KEYS, GLFW_TRUE);
    while (!glfwWindowShouldClose(window)) {
        if (paused) glfwWaitEvents();
        else glfwPollEvents();
        if (glfwWindowShouldClose(window) || pressed(GLFW_KEY_ESCAPE)) break;
        int w, h;
        glfwGetFramebufferSize(window, &w, &h);
        if (!w || !h) {
            glfwWaitEventsTimeout(0.1);
            continue;
        }
        const double now = glfwGetTime();
        const float dt = std::min(float(now - previous), 0.1f);
        previous = now;
        bool changed = camera.move(window, dt);
        if (pressed(GLFW_KEY_R)) { camera = {}; changed = true; }
        if (pressed(GLFW_KEY_L)) { opt.direct = !opt.direct; changed = true; }
        if (pressed(GLFW_KEY_N)) opt.denoise = !opt.denoise;
        if (pressed(GLFW_KEY_EQUAL)) exposure = std::min(6.f, exposure + 0.25f);
        if (pressed(GLFW_KEY_MINUS)) exposure = std::max(-6.f, exposure - 0.25f);
        if (pressed(GLFW_KEY_SPACE)) {
            paused = !paused;
            if (!paused) pauseAt = renderer.spp() + 2048;
        }
        if (changed) {
            renderer.reset();
            pauseAt = 2048;
            perFrame = 1;
            paused = false;
        }
        if (!paused || !renderer.spp()) {
            // Let stationary views accumulate multiple paths per refresh.
            if (!changed && renderer.spp()) {
                if (dt < 0.018f) perFrame = std::min(perFrame + 1, 16);
                if (dt > 0.022f) perFrame = std::max(perFrame / 2, 1);
            }
            renderer.accumulate(camera, opt.depth, opt.direct, std::min(perFrame, int(pauseAt - renderer.spp())));
            if (renderer.spp() >= pauseAt) paused = true;
        }
        renderer.compose(opt.denoise, exposure);
        renderer.present(w, h);
        if (pressed(GLFW_KEY_P)) {
            auto stamp = std::chrono::system_clock::now().time_since_epoch();
            auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(stamp).count();
            renderer.save("capture-" + std::to_string(ms) + ".png");
        }
        glfwSwapBuffers(window);
        ++frames;
        if (paused || now - lastTitle >= 0.25) {
            std::ostringstream text;
            text << "SimplePathTracing | " << renderer.spp() << " spp | "
                 << (paused ? "paused" : std::to_string(int(frames / (now - lastTitle))) + " fps")
                 << (opt.direct ? " | MIS" : " | BSDF") << (opt.denoise ? " | denoised" : " | raw")
                 << " | EV " << exposure;
            glfwSetWindowTitle(window, text.str().c_str());
            lastTitle = now;
            frames = 0;
        }
    }
}

struct Glfw {
    Glfw() {
        glfwSetErrorCallback([](int, const char* message) { std::cerr << message << '\n'; });
        if (!glfwInit()) throw std::runtime_error("GLFW initialization failed");
    }
    ~Glfw() { glfwTerminate(); }
};
} // namespace

int main(int argc, char** argv) try {
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        std::cout << "SimplePathTracing [--width W] [--height H] [--depth D] [--no-direct] [--no-denoise]\n"
                     "                  [--samples N [--output image.png]]\n";
        return 0;
    }
    const Options opt = parse(argc, argv);
    Glfw glfw;
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_VISIBLE, opt.samples ? GLFW_FALSE : GLFW_TRUE);
    const double scale = std::min({1.0, 1600.0 / opt.width, 900.0 / opt.height});
    std::unique_ptr<GLFWwindow, decltype(&glfwDestroyWindow)> window(
        glfwCreateWindow(opt.samples ? 64 : std::max(1, int(opt.width * scale)),
                         opt.samples ? 64 : std::max(1, int(opt.height * scale)),
                         "SimplePathTracing", nullptr, nullptr), glfwDestroyWindow);
    if (!window) throw std::runtime_error("OpenGL 4.3 window creation failed");
    glfwMakeContextCurrent(window.get());
    auto load = [](const char* name) { return reinterpret_cast<void*>(glfwGetProcAddress(name)); };
    if (!gladLoadGLLoader(load) || !GLAD_GL_VERSION_4_3)
        throw std::runtime_error("OpenGL 4.3 is required");
    std::cout << glGetString(GL_RENDERER) << " | " << glGetString(GL_VERSION) << '\n';
    const auto dir = std::filesystem::absolute(argv[0]).parent_path() / "shaders";
    Renderer renderer(dir, opt.width, opt.height);
    if (opt.samples) batch(renderer, opt);
    else interactive(window.get(), renderer, opt);
    return 0;
} catch (const std::exception& e) {
    std::cerr << "Error: " << e.what() << '\n';
    return 1;
}
