#pragma once
#include <glad/glad.h>
#include <GLFW/glfw3.h>
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>

struct Camera {
    glm::vec3 position{0, 0, 16};
    float yaw = 0, pitch = 0;

    glm::vec3 forward() const {
        return {std::sin(yaw) * std::cos(pitch), std::sin(pitch), -std::cos(yaw) * std::cos(pitch)};
    }
    glm::vec3 right() const { return {std::cos(yaw), 0, std::sin(yaw)}; }

    glm::mat3 basis(float aspect) const {
        const float scale = std::tan(glm::radians(15.f)); // 30 degree vertical FOV
        return {right() * (scale * aspect), glm::cross(right(), forward()) * scale, forward()};
    }

    bool move(GLFWwindow* window, float dt) {
        auto axis = [window](int positive, int negative) {
            return float(glfwGetKey(window, positive) - glfwGetKey(window, negative));
        };
        const float turn = axis(GLFW_KEY_RIGHT, GLFW_KEY_LEFT);
        const float tilt = axis(GLFW_KEY_UP, GLFW_KEY_DOWN);
        yaw += turn * dt;
        pitch = std::clamp(pitch + tilt * dt, -1.55f, 1.55f);
        const auto delta = forward() * axis(GLFW_KEY_W, GLFW_KEY_S)
                         + right() * axis(GLFW_KEY_D, GLFW_KEY_A)
                         + glm::vec3(0, axis(GLFW_KEY_E, GLFW_KEY_Q), 0);
        position += delta * (dt * 4.f);
        return turn != 0 || tilt != 0 || delta != glm::vec3(0);
    }
};
