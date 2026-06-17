// DMA Speed Test - C++ / Dear ImGui (GLFW + OpenGL3, cross-platform)

#include "imgui.h"
#include "backends/imgui_impl_glfw.h"
#include "backends/imgui_impl_opengl3.h"

#include <GLFW/glfw3.h>

#include <cstdio>
#include <cstdlib>
#include <string>

#include "dma.h"
#include "gui.h"
#include "updater.h"

static void glfw_error_cb(int code, const char* desc) {
    std::fprintf(stderr, "GLFW error %d: %s\n", code, desc);
}

static std::string exeDirPath(); // shared with dma.cpp via header? keep local copy

#if defined(_WIN32)
  #include <windows.h>
  static std::string exeDirPath() {
      char buf[1024] = {};
      DWORD n = GetModuleFileNameA(nullptr, buf, sizeof(buf));
      for (DWORD i = n; i > 0; --i) {
          if (buf[i - 1] == '\\' || buf[i - 1] == '/') { buf[i] = 0; break; }
      }
      return buf;
  }
#else
  #include <limits.h>
  #include <unistd.h>
  static std::string exeDirPath() {
      char buf[PATH_MAX] = {};
      ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
      if (n <= 0) return "./";
      buf[n] = 0;
      for (ssize_t i = n; i > 0; --i) {
          if (buf[i - 1] == '/') { buf[i] = 0; break; }
      }
      return buf;
  }
#endif

int main(int, char**) {
    glfwSetErrorCallback(glfw_error_cb);
    if (!glfwInit()) return 1;

    // GL 3.3 core
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);

    GLFWwindow* window = glfwCreateWindow(1100, 820, "DMA Speed Test", nullptr, nullptr);
    if (!window) { glfwTerminate(); return 1; }
    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO(); (void)io;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    static std::string iniPath = exeDirPath() + "dma-speed-test.ini";
    io.IniFilename = iniPath.c_str();

    ImGui::StyleColorsDark();
    ImGuiStyle& st = ImGui::GetStyle();
    st.WindowRounding   = 6.0f;
    st.FrameRounding    = 4.0f;
    st.GrabRounding     = 4.0f;
    st.WindowPadding    = ImVec2(14, 12);
    st.FramePadding     = ImVec2(8, 5);
    st.ItemSpacing      = ImVec2(10, 8);

    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init("#version 330 core");

    dma::Engine  engine;
    upd::Updater updater;
    updater.start();

    while (!glfwWindowShouldClose(window)) {
        glfwPollEvents();

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();

        gui::draw(engine, updater);

        ImGui::Render();
        int display_w, display_h;
        glfwGetFramebufferSize(window, &display_w, &display_h);
        glViewport(0, 0, display_w, display_h);
        glClearColor(0.06f, 0.07f, 0.09f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        glfwSwapBuffers(window);
    }

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}
