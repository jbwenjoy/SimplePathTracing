// Single-context benchmark. All variants use the same textures, viewport and timing code.
#include "renderer.h"
#include "legacy_shape.h"
#include <bit>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <memory>
#include <numeric>
#include <random>
#include <sstream>

namespace {
constexpr int W = 1920, H = 1080, Samples = 32, Rounds = 9;
constexpr int PostRepeats = 128;
const Camera camera;

// Bake object data into GLSL so the compiler can fold the box rotations etc.
// Use the original pivot, quantized angles, and materials for a fair comparison.
void bake(const std::vector<Shape>& scene) {
    std::ifstream input("baked.in");
    std::string source(std::istreambuf_iterator<char>{input}, {});
    input.close();
    std::ostringstream code;
    code << std::scientific << std::setprecision(9);
    auto vec = [&](const float* v) {
        code << "vec3(" << v[0] << "," << v[1] << "," << v[2] << ")";
    };
    code << "const InputShape input_obj[] = InputShape[](";
    for (const auto& s : scene) {
        if (&s != scene.data()) code << ",";
        code << "\nInputShape(Shape(";
        vec(s.A);
        code << "," << s.shape_type << "u,";
        vec(s.B);
        auto param = s.shape_type == 1 ? 0u : std::bit_cast<uint32_t>(s.rotation);
        code << "," << param << "u,0.0), Material(";
        vec(s.C);
        code << "," << s.param << ",";
        vec(s.D);
        code << "," << s.mat_type << "u))";
    }
    code << ");";
    source.replace(source.find("@SCENE@"), 7, code.str());
    std::ofstream("baked.comp") << source;
}

struct Case {
    std::string name, group;
    int tiles, direct; // -1 selects the original shader interface
    std::unique_ptr<Program> shader;
    GLint local[3]{}, iteration = -1, chunk = -1;

    void setup() {
        shader = std::make_unique<Program>(".", std::initializer_list<std::pair<GLenum, const char*>>{
            {GL_COMPUTE_SHADER, (name + ".comp").c_str()}});
        shader->use();
        GLint id;
        glGetIntegerv(GL_CURRENT_PROGRAM, &id);
        glGetProgramiv(id, GL_COMPUTE_WORK_GROUP_SIZE, local);
        if (direct < 0) {
            auto uniform = [id](const char* key) { return glGetUniformLocation(id, key); };
            const float y = std::tan(glm::radians(30.f) * 0.5f), x = y * (float(W) / H);
            glUniform3f(uniform("cam.origin"), 0, 0, 16);
            glUniform3f(uniform("cam.lower_left"), -x, -y, 15);
            glUniform3f(uniform("cam.horz"), 2*x, 0, 0);
            glUniform3f(uniform("cam.vert"), 0, 2*y, 0);
            glUniform1f(uniform("cam.lens_radius"), 0);
            glUniform1i(uniform("skybox_active"), 1);
            glUniform2i(uniform("tileSize"), W / tiles, H / tiles);
            iteration = uniform("iteration");
            chunk = uniform("chunk");
        } else {
            glUniform1i(1, 5);
            glUniform3fv(2, 1, glm::value_ptr(camera.position));
            glUniformMatrix3fv(3, 1, GL_FALSE, glm::value_ptr(camera.basis(float(W) / H)));
            glUniform1i(6, direct);
        }
        checkGL();
    }

    void trace(int count) const {
        shader->use();
        const int w = W / tiles, h = H / tiles;
        const int gx = (w + local[0] - 1) / local[0], gy = (h + local[1] - 1) / local[1];
        for (int i = 0; i < count; ++i) {
            if (direct < 0) glUniform1i(iteration, i);
            else glUniform1ui(0, i);
            for (int j = 0; j < tiles * tiles; ++j) {
                if (direct < 0) glUniform2i(chunk, j % tiles * w, j / tiles * h);
                glDispatchCompute(gx, gy, 1);
                glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_SHADER_STORAGE_BARRIER_BIT |
                                GL_TEXTURE_FETCH_BARRIER_BIT);
            }
        }
    }
};

void run(const char* shaders) {
    Renderer renderer(shaders, W, H);
    GLint history;
    glGetIntegeri_v(GL_IMAGE_BINDING_NAME, 0, &history);
    std::vector<uint32_t> seeds(W * H);
    std::default_random_engine rng;
    std::uniform_int_distribution<uint32_t> dist;
    for (int i = 0; i < W; ++i)
        for (int j = 0; j < H; ++j) seeds[j * W + i] = dist(rng);

    #include "scene.inc"
    static_assert(sizeof(Shape) == 80);
    bake(obj);
    GLuint buffers[2], timer;
    glGenQueries(1, &timer);
    glGenBuffers(2, buffers);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, buffers[1]);
    glBufferData(GL_SHADER_STORAGE_BUFFER, obj.size() * sizeof(Shape), obj.data(), GL_STATIC_DRAW);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, buffers[0]);
    glBufferData(GL_SHADER_STORAGE_BUFFER, seeds.size() * sizeof(uint32_t), seeds.data(), GL_DYNAMIC_DRAW);

    std::ifstream manifest("cases.txt");
    std::vector<Case> cases;
    Case item;
    while (manifest >> item.name >> item.tiles >> item.direct >> item.group) {
        item.setup();
        cases.push_back(std::move(item));
    }
    if (cases.empty()) throw std::runtime_error("Missing cases.txt");
    std::vector<float> zeros(W * H * 4), pixels(zeros.size()), legacy, modern;
    auto reset = [&] {
        glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT | GL_TEXTURE_UPDATE_BARRIER_BIT);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, buffers[0]);
        glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, seeds.size() * sizeof(uint32_t), seeds.data());
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, history);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, W, H, GL_RGBA, GL_FLOAT, zeros.data());
    };
    auto validate = [&](const Case& c) {
        glMemoryBarrier(GL_TEXTURE_UPDATE_BARRIER_BIT);
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, pixels.data());
        checkGL();
        for (size_t i = 0; i < pixels.size(); i += 4) {
            if (!std::isfinite(pixels[i] + pixels[i+1] + pixels[i+2]) || pixels[i+3] != 1.f)
                throw std::runtime_error("Invalid or unwritten pixel: " + c.name);
        }
        if (c.group == "-") return;
        auto& reference = c.group == "legacy" ? legacy : modern;
        if (reference.empty()) reference = pixels;
        if (std::memcmp(reference.data(), pixels.data(), pixels.size() * sizeof(float)) != 0)
            throw std::runtime_error("Different RGBA32F output: " + c.name);
    };

    std::ofstream csv("raw.csv");
    if (!csv) throw std::runtime_error("Cannot write raw.csv");
    csv << "round,order,variant,iterations,gpu_ms_per_iteration,wall_ms_per_iteration\n"
        << std::fixed << std::setprecision(7);
    std::mt19937 shuffle(5090);
    std::vector<size_t> order(cases.size() + 2);
    std::iota(order.begin(), order.end(), 0);
    for (int round = 1; round <= Rounds; ++round) {
        std::shuffle(order.begin(), order.end(), shuffle);
        int position = 0;
        for (size_t index : order) {
            const bool post = index >= cases.size(), filtered = index == cases.size() + 1;
            const int count = post ? PostRepeats : Samples;
            const std::string name = post ? (filtered ? "post_filter" : "post_plain") : cases[index].name;
            if (post) {
                renderer.reset();
                renderer.accumulate(camera, 5, true, Samples);
                for (int i = 0; i < 4; ++i) renderer.compose(filtered, 0);
            } else {
                reset();
                cases[index].trace(4);
                reset();
            }
            glFinish();
            checkGL();
            const double start = glfwGetTime();
            glBeginQuery(GL_TIME_ELAPSED, timer);
            if (post) {
                for (int i = 0; i < count; ++i) renderer.compose(filtered, 0);
            } else {
                cases[index].trace(count);
            }
            glEndQuery(GL_TIME_ELAPSED);
            glFinish();
            const double wall = (glfwGetTime() - start) * 1000.0 / count;
            GLuint64 ns = 0;
            glGetQueryObjectui64v(timer, GL_QUERY_RESULT, &ns);
            checkGL();
            if (!ns) throw std::runtime_error("Empty GPU timer query");
            if (round == 1 && !post) validate(cases[index]);
            csv << round << ',' << ++position << ',' << name << ',' << count << ','
                << ns / (1e6 * count) << ',' << wall << std::endl;
        }
        if (round == 1) std::cout << "Pixel coverage and RGBA32F equivalence checks passed.\n";
        std::cout << "Completed round " << round << "/" << Rounds << std::endl;
    }
    glDeleteQueries(1, &timer);
    glDeleteBuffers(2, buffers);
}
} // namespace

int main(int argc, char** argv) try {
    if (argc != 2 || !glfwInit()) return 1;
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    GLFWwindow* window = glfwCreateWindow(64, 64, "Ablation", nullptr, nullptr);
    if (!window) throw std::runtime_error("OpenGL window creation failed");
    glfwMakeContextCurrent(window);
    auto load = [](const char* name) { return reinterpret_cast<void*>(glfwGetProcAddress(name)); };
    if (!gladLoadGLLoader(load) || !GLAD_GL_VERSION_4_3) return 1;
    std::cout << glGetString(GL_RENDERER) << " | " << glGetString(GL_VERSION) << std::endl;
    run(argv[1]);
    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
