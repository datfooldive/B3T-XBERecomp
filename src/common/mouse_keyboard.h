#pragma once
#include <cstdint>
#include <string>

namespace input {
struct Pad;
}

namespace pc_input {

bool OnMessage(void* hwnd, uint32_t msg, uintptr_t wp, intptr_t lp, intptr_t* result);
void PollPad(int port, input::Pad& pad);

bool MenuOpen();
void SetMenuOpen(bool open);

void SetInMenu(bool in_menu);
void SetTextEntry(bool on);
std::u16string TakeChars();
bool KeyboardActive();
bool Cursor(float& nx, float& ny, bool& lmb_click, bool& rmb_click);
int TakeWheel();

void TapConfirm();
void TapBack();
void TapUp();
void TapDown();

}
