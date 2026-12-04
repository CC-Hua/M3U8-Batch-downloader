CXX := D:/Program Files (x86)/mingw64/bin/g++.exe
WINDRES := D:/Program Files (x86)/mingw64/bin/windres.exe
CXXFLAGS := -std=c++17 -O2 -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0601 -DWINVER=0x0601 -Wall -Wextra -Wno-unused-parameter
LDFLAGS := -mwindows -municode -static -static-libgcc -static-libstdc++ -lwinhttp -lbcrypt -lws2_32 -lcomctl32 -lshell32 -lole32 -luuid -lshlwapi -lgdi32 -luser32 -limm32 -lpowrprof
SRC := src/main.cpp src/util.cpp src/aes.cpp src/http_client.cpp src/m3u8.cpp src/task.cpp src/http_server.cpp src/ui.cpp src/aria2_client.cpp src/shutdown.cpp src/plugin_bridge.cpp src/merge_dialog.cpp src/extra_dialogs.cpp
OBJ := $(patsubst src/%.cpp,build/%.o,$(SRC))
RES := build/app_res.o
TARGET := dist/M3U8_Rewrite_v0.0.38.exe

all: $(TARGET)

build/%.o: src/%.cpp
	@if not exist build mkdir build
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(RES): res/app.rc res/app.ico res/app.manifest res/sponsor.bmp
	$(WINDRES) --preprocessor=E:/mingw64/bin/cpp.exe -I res -i res/app.rc -o $(RES)

$(TARGET): $(OBJ) $(RES)
	@if not exist dist mkdir dist
	$(CXX) $(OBJ) $(RES) -o $(TARGET) $(LDFLAGS)

clean:
	@if exist build del /q build\* 2>nul
	@if exist dist del /q dist\* 2>nul

.PHONY: all clean







