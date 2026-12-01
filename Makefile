# Lingban pet:clang++ (x86_64-pc-windows-msvc) → build/pet.exe,GLFW 静态编入
CXX     := clang++
CC      := clang
BUILD   := build
OBJ     := $(BUILD)/obj
TARGET  := $(BUILD)/pet.exe

CXXFLAGS := -std=c++20 -O2 -g -MMD -MP
CPPFLAGS := -Isrc/pet -Isrc/client/include -Ithird_party -Ithird_party/glad/include -Ithird_party/glfw/include -Ithird_party/stb/include
# 第三方 C 代码用 clang(C)编;改这两行里的选项后要 mingw32-make clean(make 不跟踪命令行变化)
CFLAGS   := -O2 -g -MMD -MP -D_CRT_SECURE_NO_WARNINGS -Ithird_party/glfw/include -Ithird_party/glad/include

# 对应 third_party/glfw/src/CMakeLists.txt 里 Win32 + null 后端的那一组
GLFW_SRCS := context init input monitor platform vulkan window \
             egl_context osmesa_context null_init null_monitor null_window null_joystick \
             win32_init win32_joystick win32_monitor win32_window \
             win32_thread win32_time win32_module wgl_context
GLFW_OBJS := $(GLFW_SRCS:%=$(OBJ)/glfw_%.o)
PET_OBJS  := $(patsubst src/pet/%.cpp,$(OBJ)/%.o,$(wildcard src/pet/*.cpp))
# 通信库直接编进 pet：client 的 CMake 走 MSVC, 这里跟 pet 同一条 clang 工具链更省事
CLIENT_SRCS := src/client/protocol.cpp src/client/backend_client.cpp src/client/controller.cpp
CLIENT_OBJS := $(patsubst src/client/%.cpp,$(OBJ)/client_%.o,$(CLIENT_SRCS))
GLAD_OBJ  := $(OBJ)/glad.o
LDLIBS    := -lopengl32 -lgdi32 -luser32 -lshell32 -ldwmapi -llegacy_stdio_definitions -lwinhttp -lws2_32

all: $(TARGET)

$(TARGET): $(PET_OBJS) $(CLIENT_OBJS) $(GLAD_OBJ) $(GLFW_OBJS) | $(OBJ)
	$(CXX) -o $@ $^ $(LDLIBS)

$(OBJ)/%.o: src/pet/%.cpp | $(OBJ)
	$(CXX) $(CXXFLAGS) $(CPPFLAGS) -c $< -o $@

$(OBJ)/client_%.o: src/client/%.cpp | $(OBJ)
	$(CXX) $(CXXFLAGS) $(CPPFLAGS) -c $< -o $@

$(OBJ)/glad.o: third_party/glad/src/glad.c | $(OBJ)
	$(CC) $(CFLAGS) -c $< -o $@

$(OBJ)/glfw_%.o: third_party/glfw/src/%.c | $(OBJ)
	$(CC) $(CFLAGS) -D_GLFW_WIN32 -c $< -o $@

$(OBJ):
	@if not exist "$(OBJ)" mkdir "$(OBJ)"

# 只删编译产物; build/assets 是资源目录, 不能跟着删
# cmd 内建命令不认正斜杠路径, 要换成反斜杠
clean:
	@if exist "$(subst /,\,$(OBJ))" rmdir /s /q "$(subst /,\,$(OBJ))"
	@if exist "$(subst /,\,$(TARGET))" del /q "$(subst /,\,$(TARGET))"
	@if exist "$(subst /,\,$(BUILD)/chat_check.exe)" del /q "$(subst /,\,$(BUILD)/chat_check.exe)"

# 无窗口自检: chat.cpp 的扫描/收发/重连, 需要先起 python -m ai_service --mock
check: $(BUILD)/chat_check.exe

$(BUILD)/chat_check.exe: src/pet/tools/chat_check.cpp $(OBJ)/chat.o $(OBJ)/log.o $(CLIENT_OBJS) | $(OBJ)
	$(CXX) $(CXXFLAGS) $(CPPFLAGS) -o $@ $^ $(LDLIBS)

-include $(wildcard $(OBJ)/*.d)

.PHONY: all clean check
