#pragma once
struct wlr_box;

#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace umbriel {

  class DesktopOutput;
  class View;

  // Where scratchpads were before their output disappeared, with their floating windows' places on it, until it
  // returns.
  class ScratchpadAway {
  public:
    // Keeps the first home when a pad is moved on from output to output.
    void
    remember(std::string_view pad, const DesktopOutput& home, const wlr_box& area, const std::vector<View*>& windows);
    // The connector `pad` waits for, or empty.
    std::string_view homeOf(std::string_view pad) const;
    // Puts the floating windows back where they were on `home`, and stops waiting. Returns those it moved.
    std::vector<View*> settle(std::string_view pad, const wlr_box& area);
    // `view` moved to `pad`: its place goes along while that pad waits for an output too, and is dropped otherwise.
    void reassign(View* view, std::string_view pad);
    void forget(std::string_view pad);
    void forgetWindow(const View* view);

  private:
    // Fractions of the pad's usable area so a panel mapping after reconnect remaps the position only once.
    struct Position {
      View* view = nullptr;
      double x = 0.0;
      double y = 0.0;
    };
    struct Home {
      std::string output;
      std::vector<Position> positions;
    };

    std::map<std::string, Home, std::less<>> m_homes;
  };

} // namespace umbriel
