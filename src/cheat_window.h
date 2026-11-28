#pragma once
#include "cheats.h"
#include "rom_browser.h"

class Core;

class CheatWindow {
  public:
    bool visible = false;
    void draw(Core &core, const std::filesystem::path &directory);
    void reset();

  private:
    RomBrowser browser;
    std::vector<Cheat> draft;
    std::filesystem::path last_file;
    std::string error;
    int selected = -1;
    bool dirty = false, saving = false;
    void draw_list();
    void open_browser(const std::filesystem::path &directory, bool save);
};
