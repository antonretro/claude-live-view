// Pictures, first frames of clips, sound shapes, and playing a clip or sound.
#pragma once
#include "mesh.h"

bool loadPicture(const std::string& path, int maxSide, Image& out);
bool clipFrame(const std::string& path, int maxSide, Image& out, double* seconds);
// up to `n` loudness values between 0 and 1
bool soundShape(const std::string& path, int n, std::vector<float>& out, double* seconds);

// Playing. The file is read through a handle that lets others change or delete it.
struct Player;
Player* playerOpen(const std::string& path, HWND video, HWND notify, UINT msg);
void playerClose(Player* p);
void playerToggle(Player* p);
bool playerPlaying(Player* p);
bool playerFailed(Player* p);
double playerPos(Player* p);
double playerLen(Player* p);
void playerSeek(Player* p, double s);
void playerResize(Player* p);
