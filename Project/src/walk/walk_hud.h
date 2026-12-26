#ifndef WALK_HUD_H
#define WALK_HUD_H
//==============================================================================================
// HUD OF THE WALKTHROUGH: text drawn into a transparent RGBA overlay that the window shows on
// top of the image (gl_display::set_overlay). A tiny 5x7 bitmap font is built in, so no font
// files or libraries are needed. Lower-case letters are shown as capitals.
//==============================================================================================

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>


class hud_canvas {
  public:
    int w = 0, h = 0;
    std::vector<unsigned char> rgba;

    void resize(int width, int height) {
        w = width; h = height;
        rgba.assign(size_t(w) * h * 4, 0);
    }

    void clear() { std::fill(rgba.begin(), rgba.end(), 0); }

    // Semi-transparent dark box (alpha 0..255).
    void panel(int x0, int y0, int x1, int y1, int alpha = 150) {
        for (int y = std::max(0, y0); y < std::min(h, y1); y++)
            for (int x = std::max(0, x0); x < std::min(w, x1); x++) {
                unsigned char* p = &rgba[(size_t(y) * w + x) * 4];
                p[0] = 8; p[1] = 6; p[2] = 14; p[3] = (unsigned char)alpha;
            }
    }

    // Text at (x, y) (top left), each font pixel `scale` x `scale` pixels, with a dark shadow.
    // Returns the width in pixels.
    int text(int x, int y, const std::string& s, int scale, unsigned char r, unsigned char g,
             unsigned char b, int alpha = 255) {
        draw(x + scale, y + scale, s, scale, 0, 0, 0, alpha * 3 / 4);
        return draw(x, y, s, scale, r, g, b, alpha);
    }

    static int text_width(const std::string& s, int scale) { return int(s.size()) * 6 * scale; }

  private:
    int draw(int x, int y, const std::string& s, int scale, unsigned char r, unsigned char g,
             unsigned char b, int alpha) {
        int cx = x;
        for (char ch : s) {
            const char* const* gl = glyph(ch);
            if (gl) {
                for (int row = 0; row < 7; row++)
                    for (int col = 0; col < 5; col++) {
                        if (gl[row][col] != '#') continue;
                        for (int dy = 0; dy < scale; dy++)
                            for (int dx = 0; dx < scale; dx++)
                                put(cx + col * scale + dx, y + row * scale + dy, r, g, b, alpha);
                    }
            }
            cx += 6 * scale;
        }
        return cx - x;
    }

    void put(int x, int y, unsigned char r, unsigned char g, unsigned char b, int alpha) {
        if (x < 0 || y < 0 || x >= w || y >= h) return;
        unsigned char* p = &rgba[(size_t(y) * w + x) * 4];
        // "Over" blending onto what is already in the overlay.
        double a = alpha / 255.0, pa = p[3] / 255.0;
        double oa = a + pa * (1 - a);
        if (oa <= 0) return;
        p[0] = (unsigned char)((r * a + p[0] * pa * (1 - a)) / oa);
        p[1] = (unsigned char)((g * a + p[1] * pa * (1 - a)) / oa);
        p[2] = (unsigned char)((b * a + p[2] * pa * (1 - a)) / oa);
        p[3] = (unsigned char)(oa * 255);
    }

    static const char* const* glyph(char c) {
        if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
        static const char* const A[7] = {" ### ", "#   #", "#   #", "#####", "#   #", "#   #", "#   #"};
        static const char* const B[7] = {"#### ", "#   #", "#   #", "#### ", "#   #", "#   #", "#### "};
        static const char* const C[7] = {" ### ", "#   #", "#    ", "#    ", "#    ", "#   #", " ### "};
        static const char* const D[7] = {"#### ", "#   #", "#   #", "#   #", "#   #", "#   #", "#### "};
        static const char* const E[7] = {"#####", "#    ", "#    ", "#### ", "#    ", "#    ", "#####"};
        static const char* const F[7] = {"#####", "#    ", "#    ", "#### ", "#    ", "#    ", "#    "};
        static const char* const G[7] = {" ### ", "#   #", "#    ", "# ###", "#   #", "#   #", " ####"};
        static const char* const H[7] = {"#   #", "#   #", "#   #", "#####", "#   #", "#   #", "#   #"};
        static const char* const I[7] = {" ### ", "  #  ", "  #  ", "  #  ", "  #  ", "  #  ", " ### "};
        static const char* const J[7] = {"  ###", "   # ", "   # ", "   # ", "   # ", "#  # ", " ##  "};
        static const char* const K[7] = {"#   #", "#  # ", "# #  ", "##   ", "# #  ", "#  # ", "#   #"};
        static const char* const L[7] = {"#    ", "#    ", "#    ", "#    ", "#    ", "#    ", "#####"};
        static const char* const M[7] = {"#   #", "## ##", "# # #", "# # #", "#   #", "#   #", "#   #"};
        static const char* const N[7] = {"#   #", "#   #", "##  #", "# # #", "#  ##", "#   #", "#   #"};
        static const char* const O[7] = {" ### ", "#   #", "#   #", "#   #", "#   #", "#   #", " ### "};
        static const char* const P[7] = {"#### ", "#   #", "#   #", "#### ", "#    ", "#    ", "#    "};
        static const char* const Q[7] = {" ### ", "#   #", "#   #", "#   #", "# # #", "#  # ", " ## #"};
        static const char* const R[7] = {"#### ", "#   #", "#   #", "#### ", "# #  ", "#  # ", "#   #"};
        static const char* const S[7] = {" ####", "#    ", "#    ", " ### ", "    #", "    #", "#### "};
        static const char* const T[7] = {"#####", "  #  ", "  #  ", "  #  ", "  #  ", "  #  ", "  #  "};
        static const char* const U[7] = {"#   #", "#   #", "#   #", "#   #", "#   #", "#   #", " ### "};
        static const char* const V[7] = {"#   #", "#   #", "#   #", "#   #", "#   #", " # # ", "  #  "};
        static const char* const W[7] = {"#   #", "#   #", "#   #", "# # #", "# # #", "# # #", " # # "};
        static const char* const X[7] = {"#   #", "#   #", " # # ", "  #  ", " # # ", "#   #", "#   #"};
        static const char* const Y[7] = {"#   #", "#   #", " # # ", "  #  ", "  #  ", "  #  ", "  #  "};
        static const char* const Z[7] = {"#####", "    #", "   # ", "  #  ", " #   ", "#    ", "#####"};
        static const char* const D0[7] = {" ### ", "#   #", "#  ##", "# # #", "##  #", "#   #", " ### "};
        static const char* const D1[7] = {"  #  ", " ##  ", "  #  ", "  #  ", "  #  ", "  #  ", " ### "};
        static const char* const D2[7] = {" ### ", "#   #", "    #", "   # ", "  #  ", " #   ", "#####"};
        static const char* const D3[7] = {"#####", "   # ", "  #  ", "   # ", "    #", "#   #", " ### "};
        static const char* const D4[7] = {"   # ", "  ## ", " # # ", "#  # ", "#####", "   # ", "   # "};
        static const char* const D5[7] = {"#####", "#    ", "#### ", "    #", "    #", "#   #", " ### "};
        static const char* const D6[7] = {"  ## ", " #   ", "#    ", "#### ", "#   #", "#   #", " ### "};
        static const char* const D7[7] = {"#####", "    #", "   # ", "  #  ", " #   ", " #   ", " #   "};
        static const char* const D8[7] = {" ### ", "#   #", "#   #", " ### ", "#   #", "#   #", " ### "};
        static const char* const D9[7] = {" ### ", "#   #", "#   #", " ####", "    #", "   # ", " ##  "};
        static const char* const DOT[7]   = {"     ", "     ", "     ", "     ", "     ", " ##  ", " ##  "};
        static const char* const COMMA[7] = {"     ", "     ", "     ", "     ", " ##  ", "  #  ", " #   "};
        static const char* const COLON[7] = {"     ", " ##  ", " ##  ", "     ", " ##  ", " ##  ", "     "};
        static const char* const MINUS[7] = {"     ", "     ", "     ", "#####", "     ", "     ", "     "};
        static const char* const PLUS[7]  = {"     ", "  #  ", "  #  ", "#####", "  #  ", "  #  ", "     "};
        static const char* const SLASH[7] = {"     ", "    #", "   # ", "  #  ", " #   ", "#    ", "     "};
        static const char* const PCT[7]   = {"##   ", "##  #", "   # ", "  #  ", " #   ", "#  ##", "   ##"};
        static const char* const BAR[7]   = {"  #  ", "  #  ", "  #  ", "  #  ", "  #  ", "  #  ", "  #  "};
        static const char* const LBR[7]   = {" ### ", " #   ", " #   ", " #   ", " #   ", " #   ", " ### "};
        static const char* const RBR[7]   = {" ### ", "   # ", "   # ", "   # ", "   # ", "   # ", " ### "};
        static const char* const LPA[7]   = {"   # ", "  #  ", " #   ", " #   ", " #   ", "  #  ", "   # "};
        static const char* const RPA[7]   = {" #   ", "  #  ", "   # ", "   # ", "   # ", "  #  ", " #   "};
        static const char* const EQ[7]    = {"     ", "     ", "#####", "     ", "#####", "     ", "     "};
        static const char* const LT[7]    = {"   # ", "  #  ", " #   ", "#    ", " #   ", "  #  ", "   # "};
        static const char* const GT[7]    = {" #   ", "  #  ", "   # ", "    #", "   # ", "  #  ", " #   "};
        static const char* const EXC[7]   = {"  #  ", "  #  ", "  #  ", "  #  ", "  #  ", "     ", "  #  "};
        static const char* const QUE[7]   = {" ### ", "#   #", "    #", "   # ", "  #  ", "     ", "  #  "};
        static const char* const APO[7]   = {"  #  ", "  #  ", " #   ", "     ", "     ", "     ", "     "};
        static const char* const STAR[7]  = {"     ", "# # #", " ### ", "#####", " ### ", "# # #", "     "};
        static const char* const UND[7]   = {"     ", "     ", "     ", "     ", "     ", "     ", "#####"};
        static const char* const* letters[26] = {A, B, C, D, E, F, G, H, I, J, K, L, M,
                                                  N, O, P, Q, R, S, T, U, V, W, X, Y, Z};
        static const char* const* digits[10] = {D0, D1, D2, D3, D4, D5, D6, D7, D8, D9};
        if (c >= 'A' && c <= 'Z') return letters[c - 'A'];
        if (c >= '0' && c <= '9') return digits[c - '0'];
        switch (c) {
            case '.': return DOT;   case ',': return COMMA; case ':': return COLON;
            case '-': return MINUS; case '+': return PLUS;  case '/': return SLASH;
            case '%': return PCT;   case '|': return BAR;   case '[': return LBR;
            case ']': return RBR;   case '(': return LPA;   case ')': return RPA;
            case '=': return EQ;    case '<': return LT;    case '>': return GT;
            case '!': return EXC;   case '?': return QUE;   case '\'': return APO;
            case '*': return STAR;  case '_': return UND;
            default:  return nullptr;
        }
    }
};


#endif
