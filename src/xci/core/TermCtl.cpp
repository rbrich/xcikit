// TermCtl.cpp created on 2018-07-09 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2018-2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

// References:
// * terminal control sequences:
//   - https://en.wikipedia.org/wiki/ANSI_escape_code
//   - https://www.ecma-international.org/wp-content/uploads/ECMA-48_5th_edition_june_1991.pdf
//   - https://invisible-island.net/xterm/ctlseqs/ctlseqs.html
//   - https://docs.microsoft.com/en-us/windows/console/console-virtual-terminal-sequences
//   - https://xtermjs.org/docs/api/vtfeatures/
//   - terminfo(5), https://manpages.debian.org/testing/ncurses-bin/terminfo.5.en.html
// * raw mode:
//   - https://en.wikipedia.org/wiki/POSIX_terminal_interface
//   - termios(4)

#include "TermCtl.h"
#include "log.h"
#include <xci/compat/unistd.h>
#include <xci/core/string.h>
#include <xci/core/file.h>
#include <xci/config.h>

#include <tao/pegtl.hpp>
namespace pegtl = tao::pegtl;

#ifdef _WIN32
    static_assert(sizeof(unsigned long) == sizeof(DWORD));
#else
    #include <termios.h>
    #include <sys/ioctl.h>
    #include <sys/select.h>
#endif

#if XCI_WITH_TERMINFO == 1
    #include <term.h>
#endif

#include <algorithm>
#include <utility>
#include <array>
#include <cassert>
#include <cerrno>

namespace xci::core {

#define ESC     "\x1b"  // 01/11
#define CSI8    "\x9b"  // 09/11
#define CSI     ESC "[" // "[" == 05/11
#define SS3     ESC "O"


// fallbacks - used when missing in TInfo or when built without it
static constexpr auto xci_cursor_up               = CSI "A";
static constexpr auto xci_cursor_down             = CSI "B";
static constexpr auto xci_cursor_right            = CSI "C";
static constexpr auto xci_cursor_left             = CSI "D";
static constexpr auto xci_enter_bold_mode         = CSI "1m";
static constexpr auto xci_enter_dim_mode          = CSI "2m";
static constexpr auto xci_enter_italics_mode      = CSI "3m";
static constexpr auto xci_enter_underline_mode    = CSI "4m";
static constexpr auto xci_enter_blink_mode        = CSI "5m";
static constexpr auto xci_enter_reverse_mode      = CSI "7m";
static constexpr auto xci_exit_italics_mode       = CSI "23m";
static constexpr auto xci_exit_underline_mode     = CSI "24m";
static constexpr auto xci_exit_attribute_mode     = CSI "0m";
static constexpr auto xci_set_a_foreground        = CSI "3{}m";
static constexpr auto xci_set_a_background        = CSI "4{}m";
static constexpr auto xci_parm_up_cursor          = CSI "{}A";   // move cursor up N lines
static constexpr auto xci_parm_down_cursor        = CSI "{}B";   // move cursor down N lines
static constexpr auto xci_parm_right_cursor       = CSI "{}C";   // move cursor right N spaces
static constexpr auto xci_parm_left_cursor        = CSI "{}D";   // move cursor left N spaces
static constexpr auto xci_clr_eos                 = CSI "J";     // clear screen from cursor down
static constexpr auto xci_clr_eol                 = CSI "K";     // clear line from cursor to end
static constexpr auto xci_column_address          = CSI "{}G";   // horizontal position, absolute
static constexpr auto xci_carriage_return         = "\r";
static constexpr auto xci_save_cursor             = ESC "7";
static constexpr auto xci_restore_cursor          = ESC "8";
static constexpr auto xci_clear_all_tabs          = CSI "3g";
static constexpr auto xci_set_tab                 = ESC "H";
// not found in Terminfo DB:
static constexpr auto xci_set_default_foreground  = CSI "39m";
static constexpr auto xci_set_default_background  = CSI "49m";
static constexpr auto xci_set_bright_foreground   = CSI "9{}m";
static constexpr auto xci_set_bright_background   = CSI "10{}m";
static constexpr auto xci_normal_intensity_mode   = CSI "22m";
static constexpr auto xci_enter_conceal_mode      = CSI "8m";
static constexpr auto xci_enter_strike_mode       = CSI "9m";
static constexpr auto xci_exit_blink_mode         = CSI "25m";
static constexpr auto xci_exit_reverse_mode       = CSI "27m";
static constexpr auto xci_exit_conceal_mode       = CSI "28m";
static constexpr auto xci_exit_strike_mode        = CSI "29m";
static constexpr auto xci_enter_frame_mode        = CSI "51m";
static constexpr auto xci_enter_overline_mode     = CSI "53m";
static constexpr auto xci_exit_frame_mode         = CSI "54m";
static constexpr auto xci_exit_overline_mode      = CSI "55m";
static constexpr auto xci_send_soft_reset         = CSI "!p";
static constexpr auto xci_request_cursor_position = CSI "6n";
static constexpr auto xci_clear_tab               = CSI "g";


static constexpr const char* xci_tparm(const char* seq) { return seq; }

template<typename ...Args>
static std::string xci_tparm(const char* seq, Args... args) {
    return fmt::format(fmt::runtime(seq), args...);
}

// Note that this cannot be implemented with variadic template,
// because the arguments must not be evaluated unless is_tty() is true
#define XCI_TERM_APPEND(...) (!is_tty() ? *this : _append_seq(xci_tparm(__VA_ARGS__)))

#if XCI_WITH_TERMINFO == 1
    // delegate to TermInfo, fallback to our implementation if cur_term is NULL (setupterm failed) or TInfo doesn't know a control sequence (macro returns NULL)
    #define TERM_APPEND(name, ...) (!is_tty() ? *this : (cur_term && name) ? _append_seq(tparm(name, ##__VA_ARGS__)) : _append_seq(xci_tparm(xci_ ## name, ##__VA_ARGS__)))
#else
    // delegate to our implementation
    #define TERM_APPEND(name, ...) XCI_TERM_APPEND(xci_ ## name, ##__VA_ARGS__)
#endif

namespace {
class TermInputSeq {
public:

    static TermCtl::DecodedInput lookup(std::string_view input_buffer) {
        return instance()._lookup(input_buffer);
    }

#if XCI_WITH_TERMINFO == 1
    static void populate_terminfo() {
        std::initializer_list<std::pair<const char*, TermCtl::Key>> seqs = {
                {key_enter, TermCtl::Key::Enter},
                {tab, TermCtl::Key::Tab},
                {key_backspace, TermCtl::Key::Backspace},
                {key_ic, TermCtl::Key::Insert},  // insert character
                {key_dc, TermCtl::Key::Delete},  // delete character
                {key_home, TermCtl::Key::Home},
                {key_end, TermCtl::Key::End},
                {key_ppage, TermCtl::Key::PageUp},  // prev page
                {key_npage, TermCtl::Key::PageDown},  // next page
                {key_up, TermCtl::Key::Up},
                {key_down, TermCtl::Key::Down},
                {key_right, TermCtl::Key::Right},
                {key_left, TermCtl::Key::Left},
                {key_f1, TermCtl::Key::F1},
                {key_f2, TermCtl::Key::F2},
                {key_f3, TermCtl::Key::F3},
                {key_f4, TermCtl::Key::F4},
                {key_f5, TermCtl::Key::F5},
                {key_f6, TermCtl::Key::F6},
                {key_f7, TermCtl::Key::F7},
                {key_f8, TermCtl::Key::F8},
                {key_f9, TermCtl::Key::F9},
                {key_f10, TermCtl::Key::F10},
                {key_f11, TermCtl::Key::F11},
                {key_f12, TermCtl::Key::F12},
        };
        for (const auto& [seq, key] : seqs) {
            if (seq) {
                [[maybe_unused]] const bool ok = instance().add(seq, key);
                assert(ok);
            }
        }
    }
#endif

private:
    static TermInputSeq& instance() {
        static TermInputSeq instance {
            {"\n", TermCtl::Key::Enter},
            {"\r", TermCtl::Key::Enter},
            {"\t", TermCtl::Key::Tab},
            {"\b", TermCtl::Key::Backspace},
            {"\x7f", TermCtl::Key::Backspace},
            {CSI "2~", TermCtl::Key::Insert},
            {CSI "3~", TermCtl::Key::Delete},
            {CSI "1~", TermCtl::Key::Home},  // Linux console, screen, tmux
            {CSI "4~", TermCtl::Key::End},
            {CSI "H", TermCtl::Key::Home},
            {CSI "F", TermCtl::Key::End},
            {CSI "5~", TermCtl::Key::PageUp},
            {CSI "6~", TermCtl::Key::PageDown},
            {CSI "A", TermCtl::Key::Up},
            {CSI "B", TermCtl::Key::Down},
            {CSI "C", TermCtl::Key::Right},
            {CSI "D", TermCtl::Key::Left},
            {SS3 "P", TermCtl::Key::F1},
            {SS3 "Q", TermCtl::Key::F2},
            {SS3 "R", TermCtl::Key::F3},
            {SS3 "S", TermCtl::Key::F4},
            {CSI "P", TermCtl::Key::F1},  // Ctrl+ sends CSI instead of SS3
            {CSI "Q", TermCtl::Key::F2},
            {CSI "R", TermCtl::Key::F3},
            {CSI "S", TermCtl::Key::F4},
            {CSI "[A", TermCtl::Key::F1},  // Linux console
            {CSI "[B", TermCtl::Key::F2},
            {CSI "[C", TermCtl::Key::F3},
            {CSI "[D", TermCtl::Key::F4},
            {CSI "[E", TermCtl::Key::F5},
            {CSI "15~", TermCtl::Key::F5},
            {CSI "17~", TermCtl::Key::F6},
            {CSI "18~", TermCtl::Key::F7},
            {CSI "19~", TermCtl::Key::F8},
            {CSI "20~", TermCtl::Key::F9},
            {CSI "21~", TermCtl::Key::F10},
            {CSI "23~", TermCtl::Key::F11},
            {CSI "24~", TermCtl::Key::F12},
        };
        return instance;
    }

    explicit TermInputSeq(std::initializer_list<std::pair<const char*, TermCtl::Key>> seqs) {
        for (const auto& [seq, key] : seqs) {
            [[maybe_unused]] const bool ok = add(seq, key);
            assert(ok);
        }
    }

    /// Map the sequence to the key
    /// \returns    false if the format of the sequence is not supported
    bool add(const char* seq, TermCtl::Key key) {
        const std::string_view sv = seq;
        if (sv.size() == 1) {
            // single byte
            const auto c = sv[0];
            if (c == '\x7f') {
                m_map_7f = key;
                return true;
            }
            if (c < 8 || c > 13)
                return false;
            m_lookup_8to13[c - 8] = key;
            return true;
        }
        if (sv.starts_with(CSI) && sv.size() > 2) {
            if (isdigit(sv[2])) { // 0x7e
                char* str_end;
                const long arg = strtol(seq + 2, &str_end, 10);
                if (arg < 1 || arg > long(m_lookup_csi7e.size()) || std::string_view(str_end) != "~")
                    return false;
                m_lookup_csi7e[arg - 1] = key;
                return true;
            }
            if (sv.size() == 4 && sv[2] == '[' && sv[3] >= 'A' && sv[3] <= 'E') {
                // Linux console
                m_lookup_linux_AtoE[sv[3] - 'A'] = key;
                return true;
            }
            if (sv.size() != 3 || sv[2] < 'A' || sv[2] > 'Z')
                return false;
            m_lookup_csi_AtoZ[sv[2] - 'A'] = key;
            return true;
        }
        if (sv.starts_with(SS3) && sv.size() == 3) {
            const auto c = sv[2];
            if (c >= 'A' && c <= 'Z') {
                m_lookup_ss3_AtoZ[c - 'A'] = key;
                return true;
            }
            if (c >= 'a' && c <= 'z') {
                m_lookup_ss3_atoz[c - 'a'] = key;
                return true;
            }
        }
        return false;
    }

    TermCtl::DecodedInput _lookup(std::string_view input_buffer) {
        enum { Start, Esc, Csi, CsiLinux, Ss3 } state = Start;
        uint16_t len = 0;
        std::array<unsigned, 2> arg {};  // key code, modifier
        size_t arg_i = 0;
        for (const auto c : input_buffer) {
            ++ len;
            switch (state) {
                case Start:
                    if (c == '\x1b') {
                        state = Esc;
                        continue;
                    }
                    if (c == '\x7f')
                        return {len, m_map_7f};
                    if (c >= 8 && c <= 13) {
                        const auto key = m_lookup_8to13[c - 8];
                        if (key != TermCtl::Key::Unknown)
                            return {len, key};
                    }
                    break;  // unknown
                case Esc:
                    if (c == '[') {
                        state = Csi;
                        continue;
                    }
                    if (c == 'O') {
                        state = Ss3;
                        continue;
                    }
                    break;  // unknown
                case Csi:
                    if (isdigit(c)) {
                        if (arg_i < arg.size())  // ignore excess parameters
                            arg[arg_i] = 10 * arg[arg_i] + (c - '0');
                        continue;
                    }
                    if (c == ';') {
                        ++arg_i;
                        continue;
                    }
                    if (c == '[' && len == 3) {
                        state = CsiLinux;
                        continue;
                    }
                    if (c == '~' && arg[0] != 0 && arg[0] <= 24)
                        return {len, m_lookup_csi7e[arg[0] - 1], decode_mod(arg[1])};
                    if (c >= 'A' && c <= 'Z')
                        return {len, m_lookup_csi_AtoZ[c - 'A'], decode_mod(arg[1])};
                    return {len, TermCtl::Key::Unknown};
                case CsiLinux:
                    // Linux console sends F1-F5 as CSI [ A-E
                    if (c >= 'A' && c <= 'E')
                        return {len, m_lookup_linux_AtoE[c - 'A']};
                    return {len, TermCtl::Key::Unknown};
                case Ss3:
                    if (c >= 'A' && c <= 'Z')
                        return {len, m_lookup_ss3_AtoZ[c - 'A']};
                    if (c >= 'a' && c <= 'z')
                        return {len, m_lookup_ss3_atoz[c - 'a']};
                    return {len, TermCtl::Key::Unknown};
            }
            break;  // unknown
        }
        return {0, TermCtl::Key::Unknown};
    }

    static auto decode_mod(unsigned arg) -> TermCtl::Modifier {
        if (arg == 0)
            return {};
        return TermCtl::Modifier{uint8_t(arg - 1)};
    }

    // 114 bytes in total
    TermCtl::Key m_map_7f {};
    std::array<TermCtl::Key, 6> m_lookup_8to13 {};
    std::array<TermCtl::Key, 26> m_lookup_ss3_AtoZ {};
    std::array<TermCtl::Key, 26> m_lookup_ss3_atoz {};  // VT100 function keys, numeric keypad (populated only from terminfo)
    std::array<TermCtl::Key, 26> m_lookup_csi_AtoZ {};
    std::array<TermCtl::Key, 5> m_lookup_linux_AtoE {};
    std::array<TermCtl::Key, 24> m_lookup_csi7e {};  // lookup CSI arg minus 1, e.g. "2~" is [1]
};
} // namespace

#ifdef _WIN32
DWORD TermCtl::set_console_mode(DWORD hid, DWORD req_mode)
{
    HANDLE h = GetStdHandle(hid);
    if (h == INVALID_HANDLE_VALUE)
        return bad_mode;
    DWORD orig_mode = 0;
    if (!GetConsoleMode(h, &orig_mode))
        return bad_mode;
    if (!SetConsoleMode(h, orig_mode | req_mode))
        return bad_mode;
    return orig_mode;
}
static void reset_console_mode(DWORD hid, DWORD mode)
{
    HANDLE h = GetStdHandle(hid);
    if (h != INVALID_HANDLE_VALUE)
        SetConsoleMode(h, mode);
}
#endif


TermCtl& TermCtl::stdin_instance(IsTty is_tty)
{
    static TermCtl term(STDIN_FILENO, is_tty);
    return term;
}


TermCtl& TermCtl::stdout_instance(IsTty is_tty)
{
    static TermCtl term(STDOUT_FILENO, is_tty);
    return term;
}


TermCtl& TermCtl::stderr_instance(IsTty is_tty)
{
    static TermCtl term(STDERR_FILENO, is_tty);
    return term;
}


TermCtl::TermCtl(int fd, IsTty is_tty) : m_fd(fd)
{
    set_is_tty(is_tty);
}


TermCtl::~TermCtl() {
#ifdef _WIN32
    if (m_orig_mode != bad_mode) {
        switch (m_fd) {
            case STDIN_FILENO:
                reset_console_mode(STD_INPUT_HANDLE, m_orig_mode);
                break;
            case STDOUT_FILENO:
                reset_console_mode(STD_OUTPUT_HANDLE, m_orig_mode);
                break;
            case STDERR_FILENO:
                reset_console_mode(STD_ERROR_HANDLE, m_orig_mode);
                break;
            default:
                return;
        }
    }
#else
    (void) 0;
#endif
}


void TermCtl::set_is_tty(IsTty is_tty)
{
#ifdef _WIN32
    unsigned long std_handle;
    DWORD req_mode;
    switch (m_fd) {
        case STDIN_FILENO:
            std_handle = STD_INPUT_HANDLE;
            req_mode = ENABLE_VIRTUAL_TERMINAL_INPUT;
            SetConsoleCP(CP_UTF8);
            break;
        case STDOUT_FILENO:
            std_handle = STD_OUTPUT_HANDLE;
            req_mode = ENABLE_VIRTUAL_TERMINAL_PROCESSING;
            SetConsoleOutputCP(CP_UTF8);
            break;
        case STDERR_FILENO:
            std_handle = STD_ERROR_HANDLE;
            req_mode = ENABLE_VIRTUAL_TERMINAL_PROCESSING;
            SetConsoleOutputCP(CP_UTF8);
            break;
        default:
            m_tty_ok = is_tty == IsTty::Always;
            return;
    }

    if (is_tty == IsTty::Never) {
        if (m_orig_mode != bad_mode) {
            reset_console_mode(std_handle, m_orig_mode);
            m_orig_mode = bad_mode;
        }
    } else if (m_orig_mode == bad_mode) {
        m_orig_mode = set_console_mode(std_handle, req_mode);
    }
    // Always emit sequences when forced, even if stdout is redirected.
    m_tty_ok = is_tty == IsTty::Always || m_orig_mode != bad_mode;
#else
    switch (is_tty) {
        case IsTty::Auto:
            // Do not even try if not TTY (e.g. when piping to other command)
            if (isatty(m_fd) != 1) {
                m_tty_ok = false;
                return;
            }
            break;  // go to setup below
        case IsTty::Always:
            break;  // go to setup below
        case IsTty::Never:
            m_tty_ok = false;
            return;
    }

    #if XCI_WITH_TERMINFO == 1
    // Setup terminfo, ignore failure - will fall back to built-in control sequences
    int err = 0;
    if (setupterm(nullptr, m_fd, &err) == 0 && m_fd == STDIN_FILENO)
        TermInputSeq::populate_terminfo();
    #endif

    m_tty_ok = true;
#endif
}


auto TermCtl::size() const -> Size
{
#ifndef _WIN32
    struct winsize ws;
    if (ioctl(m_fd, TIOCGWINSZ, &ws) == -1) {
        if (errno != ENOTTY)  // not a terminal (forced by IsTty::Always)
            log::error("ioctl: {m}");
        return {};
    }
    return {ws.ws_row, ws.ws_col};
#else
    HANDLE h;
    switch (m_fd) {
        case STDOUT_FILENO: h = GetStdHandle(STD_OUTPUT_HANDLE); break;
        case STDERR_FILENO: h = GetStdHandle(STD_ERROR_HANDLE); break;
        case STDIN_FILENO:
        default:
            return {};
    }
    if (h == INVALID_HANDLE_VALUE) {
        log::error("GetStdHandle: {m:l}");
        return {};
    }

    CONSOLE_SCREEN_BUFFER_INFO info;
    if (!GetConsoleScreenBufferInfo(h, &info)) {
        if (GetLastError() != ERROR_INVALID_HANDLE)  // not a console (forced by IsTty::Always)
            log::error("GetConsoleScreenBufferInfo: {m:l}");
        return {};
    }
    const auto size = info.dwSize;
    return {uint16_t(size.Y), uint16_t(size.X)};
#endif
}


TermCtl& TermCtl::fg(Color color)
{
    if (color == Color::Default)
        return XCI_TERM_APPEND(xci_set_default_foreground);
    if (color < Color::BrightBlack)
        return TERM_APPEND(set_a_foreground, static_cast<long>(color));
    // bright colors
    return XCI_TERM_APPEND(xci_set_bright_foreground, static_cast<long>(color) - static_cast<long>(Color::BrightBlack));
}

TermCtl& TermCtl::bg(Color color)
{
    if (color == Color::Default)
        return XCI_TERM_APPEND(xci_set_default_background);
    if (color < Color::BrightBlack)
        return TERM_APPEND(set_a_background, static_cast<long>(color));
    // bright colors
    return XCI_TERM_APPEND(xci_set_bright_background, static_cast<long>(color) - static_cast<long>(Color::BrightBlack));
}

TermCtl& TermCtl::mode(Mode mode)
{
    switch (mode) {
        case Mode::Normal: return normal();
        case Mode::Bold: return bold();
        case Mode::Dim: return dim();
        case Mode::Italic: return italic();
        case Mode::Underline: return underline();
        case Mode::Overline: return overline();
        case Mode::CrossOut: return cross_out();
        case Mode::Frame: return frame();
        case Mode::Blink: return blink();
        case Mode::Reverse: return reverse();
        case Mode::Hidden: return hidden();
        case Mode::NormalIntensity: return normal_intensity();
        case Mode::NoItalic: return no_italic();
        case Mode::NoUnderline: return no_underline();
        case Mode::NoOverline: return no_overline();
        case Mode::NoCrossOut: return no_cross_out();
        case Mode::NoFrame: return no_frame();
        case Mode::NoBlink: return no_blink();
        case Mode::NoReverse: return no_reverse();
        case Mode::NoHidden: return no_hidden();
    }
    std::unreachable();
}

TermCtl& TermCtl::bold() { return TERM_APPEND(enter_bold_mode); }
TermCtl& TermCtl::dim() { return TERM_APPEND(enter_dim_mode); }
TermCtl& TermCtl::italic() { return TERM_APPEND(enter_italics_mode); }
TermCtl& TermCtl::underline() { return TERM_APPEND(enter_underline_mode); }
TermCtl& TermCtl::overline() { return XCI_TERM_APPEND(xci_enter_overline_mode); }
TermCtl& TermCtl::cross_out() { return XCI_TERM_APPEND(xci_enter_strike_mode); }
TermCtl& TermCtl::frame() { return XCI_TERM_APPEND(xci_enter_frame_mode); }
TermCtl& TermCtl::blink() { return TERM_APPEND(enter_blink_mode); }
TermCtl& TermCtl::reverse() { return TERM_APPEND(enter_reverse_mode); }
TermCtl& TermCtl::hidden() { return XCI_TERM_APPEND(xci_enter_conceal_mode); }
TermCtl& TermCtl::normal_intensity() { return XCI_TERM_APPEND(xci_normal_intensity_mode); }
TermCtl& TermCtl::no_italic() { return TERM_APPEND(exit_italics_mode); }
TermCtl& TermCtl::no_underline() { return TERM_APPEND(exit_underline_mode); }
TermCtl& TermCtl::no_overline() { return XCI_TERM_APPEND(xci_exit_overline_mode); }
TermCtl& TermCtl::no_cross_out() { return XCI_TERM_APPEND(xci_exit_strike_mode); }
TermCtl& TermCtl::no_frame() { return XCI_TERM_APPEND(xci_exit_frame_mode); }
TermCtl& TermCtl::no_blink() { return XCI_TERM_APPEND(xci_exit_blink_mode); }
TermCtl& TermCtl::no_reverse() { return XCI_TERM_APPEND(xci_exit_reverse_mode); }
TermCtl& TermCtl::no_hidden() { return XCI_TERM_APPEND(xci_exit_conceal_mode); }
TermCtl& TermCtl::normal() { return TERM_APPEND(exit_attribute_mode); }

TermCtl& TermCtl::move_up() { return TERM_APPEND(cursor_up); }
TermCtl& TermCtl::move_up(unsigned n_lines) { return TERM_APPEND(parm_up_cursor, static_cast<long>(n_lines)); }
TermCtl& TermCtl::move_down() { return TERM_APPEND(cursor_down); }
TermCtl& TermCtl::move_down(unsigned n_lines) { return TERM_APPEND(parm_down_cursor, static_cast<long>(n_lines)); }
TermCtl& TermCtl::move_left() { return TERM_APPEND(cursor_left); }
TermCtl& TermCtl::move_left(unsigned n_cols) { return TERM_APPEND(parm_left_cursor, static_cast<long>(n_cols)); }
TermCtl& TermCtl::move_right() { return TERM_APPEND(cursor_right); }
TermCtl& TermCtl::move_right(unsigned n_cols) { return TERM_APPEND(parm_right_cursor, static_cast<long>(n_cols)); }
TermCtl& TermCtl::move_to_column(unsigned column) { return XCI_TERM_APPEND(xci_column_address, column + 1); }  // don't use TInfo column_address which adds 1 internally (we would need to handle that difference)
TermCtl& TermCtl::move_to_beginning() { return TERM_APPEND(carriage_return); }
TermCtl& TermCtl::_save_cursor() { return TERM_APPEND(save_cursor); }
TermCtl& TermCtl::_restore_cursor() { return TERM_APPEND(restore_cursor); }
TermCtl& TermCtl::request_cursor_position() { return XCI_TERM_APPEND(xci_request_cursor_position); }

TermCtl& TermCtl::tab_clear() { return XCI_TERM_APPEND(xci_clear_tab); }
TermCtl& TermCtl::tab_clear_all() { return TERM_APPEND(clear_all_tabs); }
TermCtl& TermCtl::tab_set() { return TERM_APPEND(set_tab); }
TermCtl& TermCtl::tab_set_every(unsigned n_cols) {
    if (n_cols == 0)
        return tab_clear_all();
    auto cols = size().cols;
    if (cols == 0)
        cols = 80;
    move_to_beginning();
    tab_clear_all();
    while (cols > n_cols) {
        move_right(n_cols).tab_set();
        cols -= n_cols;
    }
    return move_to_beginning();
}
TermCtl& TermCtl::_tab_set_all(std::span<const unsigned> n_cols) {
    move_to_beginning();
    tab_clear_all();
    for (auto n : n_cols)
        move_right(n).tab_set();
    return move_to_beginning();
}

TermCtl& TermCtl::clear_screen_down() { return TERM_APPEND(clr_eos); }
TermCtl& TermCtl::clear_line_to_end() { return TERM_APPEND(clr_eol); }

TermCtl& TermCtl::soft_reset() { return XCI_TERM_APPEND(xci_send_soft_reset); }


namespace render_parser {

struct Char : pegtl::any {};
struct Escape : pegtl::seq< pegtl::one<'\\'>, Char > {};
struct Tag : pegtl::seq< pegtl::one<'<'>, pegtl::opt<pegtl::one<'@'>>, pegtl::opt<pegtl::one<'*'>>, pegtl::plus<pegtl::ranges<'a', 'z', '_'>>, pegtl::one<'>'>> {};
struct Grammar : pegtl::must< pegtl::star<pegtl::sor<Escape, Tag, Char>>, pegtl::eof > {};

template< typename Rule >
struct Action {};

template<>
struct Action< Char > {
    template< typename ParseInput >
    static void apply( const ParseInput& in, TermCtl& t, std::string& r ) {
        r.push_back(in.peek_char());
    }
};

template<>
struct Action< Tag > {
    template< typename ParseInput >
    static bool apply( const ParseInput& in, TermCtl& t, std::string& r ) {
        auto key = in.string_view().substr(1, in.size() - 2);  // strip < >

        const auto m = TermCtl::parse_mode(key);
        if (m <= TermCtl::Mode::_Last) {
            r += t.mode(m).seq();
            return true;
        }

        bool is_bg = key.front() == '@';
        if (is_bg)
            key.remove_prefix(1);

        const auto c = TermCtl::parse_color(key);
        if (c <= TermCtl::Color::_Last) {
            if (is_bg)
                r += t.bg(c).seq();
            else
                r += t.fg(c).seq();
            return true;
        }

        return false;
    }
};

} // namespace render_parser

std::string TermCtl::render(std::string_view markup)
{
    pegtl::view_input in( markup.data(), markup.size() );
    std::string r;
    pegtl::parse< render_parser::Grammar, render_parser::Action >( in, *this, r );
    return r;
}


void TermCtl::with_raw_mode(const std::function<void()>& cb, bool isig)
{
    assert(m_fd == STDIN_FILENO);

    if (!is_tty()) {
        cb();
        return;
    }

#ifdef _WIN32
    HANDLE h = GetStdHandle(STD_INPUT_HANDLE);
    if (h == INVALID_HANDLE_VALUE)
        return;
    DWORD orig_mode = 0;
    if (!GetConsoleMode(h, &orig_mode))
        return;
    DWORD new_mode = ENABLE_VIRTUAL_TERMINAL_INPUT;
    if (isig)
        new_mode |= ENABLE_PROCESSED_INPUT;
    if (!SetConsoleMode(h, new_mode))
        return;

    cb();

    SetConsoleMode(h, orig_mode);
#else
    struct termios origtc = {};
    if (tcgetattr(m_fd, &origtc) < 0) {
        assert(!"tcgetattr failed");
        return;
    }

    struct termios newtc = origtc;
    cfmakeraw(&newtc);
    if (isig)
        newtc.c_lflag |= ISIG;
    if (tcsetattr(m_fd, TCSANOW, &newtc) < 0)  {
        assert(!"tcsetattr failed");
        return;
    }

    cb();

    if (tcsetattr(m_fd, TCSANOW, &origtc) < 0) {
        assert(!"tcsetattr failed");
        return;
    }
#endif
}


std::string TermCtl::input(std::chrono::microseconds timeout)
{
    assert(m_fd == STDIN_FILENO);

#ifdef _WIN32
    HANDLE h = GetStdHandle(STD_INPUT_HANDLE);
    if (h == INVALID_HANDLE_VALUE) {
        log::error("GetStdHandle: {m:l}");
        return {};
    }
    constexpr unsigned max_chars = 100;
    wchar_t buf[max_chars] {};
    DWORD num_chars_read = 0;
    if (!ReadConsoleW(h, buf, max_chars, &num_chars_read, nullptr)) {
        log::error("ReadConsole: {m:l}");
        return {};
    }
    return to_utf8({buf, size_t(num_chars_read)});
#else
    auto timeout_secs = std::chrono::floor<std::chrono::seconds>(timeout);
    struct timeval tv = {(time_t) timeout_secs.count(), (suseconds_t) (timeout - timeout_secs).count()};
    struct timeval* ptv = timeout == std::chrono::microseconds{} ? nullptr : &tv;
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(m_fd,&fds);

    char buf[100] {};
    ssize_t res;
    do {
        res = ::select(m_fd + 1, &fds, nullptr, nullptr, ptv);
        if (res == 0)
            return {};  // timeout
        if (res == -1) {
            if (errno == EINTR)
                continue;  // FIXME: adjust tv
            log::error("select: {m}");
            return {};
        }
        res = ::read(m_fd, buf, sizeof buf);
    } while (res < 0 && (errno == EINTR || errno == EAGAIN));
    if (res < 0) {
        log::error("read({}): {m}", m_fd);
        return {};
    }
    if (res == 0) {
        return {};  // eof
    }
    return {buf, size_t(res)};
#endif
}


std::string TermCtl::raw_input(bool isig)
{
    std::string res;
    with_raw_mode([this, &res] {
        res = input();
    }, isig);
    return res;
}


void TermCtl::write(std::string_view buf)
{
    m_at_newline = buf.ends_with('\n');
    write_raw(buf);
}


void TermCtl::write_raw(std::string_view buf) const
{
    if (m_write_cb) {
        m_write_cb(buf);
    } else {
        core::write(m_fd, buf);
    }
}


void TermCtl::RowCountingStream::write_data(std::string_view data)
{
    m_tout.write(data);
    // The data may end in the middle of a line, control sequence or UTF-8 character.
    // Keep the unfinished line, so it's always measured whole.
    m_line += data;
    const size_t end = m_line.rfind('\n');
    if (end != std::string::npos) {
        m_rows += stripped_rows(std::string_view(m_line).substr(0, end + 1), m_cols);
        m_line.erase(0, end + 1);
    }
}


void TermCtl::sanitize_newline()
{
#ifndef __EMSCRIPTEN__
    // generic solution - this works even when something sidesteps TermCtl
    // and writes directly to the terminal
    const unsigned cols = is_tty() ? size().cols : 0;
    if (cols != 0) {
        // Print the marker and pad it to full terminal width (same trick as PROMPT_SP in zsh).
        // * At col 0, this exactly fills the current line. The terminal delays wrapping
        //   until the next character, so CR returns to the same line and the marker is erased.
        // * Otherwise, the padding wraps to the next line and the marker stays visible.
        std::string buf = "⏎";
        buf.append(cols - 1, ' ');
        buf += '\r';
        buf += clear_line_to_end().seq();
        write_raw(buf);
        m_at_newline = true;
        return;
    }
#endif
    // Not a terminal, unknown width, or Xterm.js (where all output must go through TermCtl)
    if (!m_at_newline)
        write("⏎\n");
}


unsigned int TermCtl::stripped_width(std::string_view s)
{
    enum State {
        Visible,
        Esc,
        Csi,
        ConsumeOne,
    } state = Visible;
    unsigned int length = 0;
    for (auto it = s.cbegin(); it != s.cend(); it = utf8_next(it)) {
        const char32_t c32 = utf8_codepoint(&*it);
        const int c = (c32 < 256) ? int(c32) : 0;
        switch (state) {
            case Visible:
                if (c == '\033')
                    state = Esc;
                else if (c == '\n')
                    length += 1;
                else
                    length += c32_width(c32);
                break;

            case Esc:
                if (c == '[')
                    state = Csi;
                else if (strchr(" #%()*+-./", c) != nullptr)
                    // two-char ESC controls, e.g. ESC # 3
                    state = ConsumeOne;
                else
                    state = Visible;
                break;

            case Csi:
                if (isalpha(c))
                    state = Visible;
                break;

            case ConsumeOne:
                // consume one character and switch back to normal state
                state = Visible;
                break;
        }
    }
    return length;
}


unsigned int TermCtl::stripped_rows(std::string_view s, unsigned int cols)
{
    if (s.empty())
        return 0;
    if (s.ends_with('\n'))
        s.remove_suffix(1);
    unsigned int rows = 0;
    for (const auto line : split(s, '\n')) {
        // long lines are wrapped by the terminal
        const unsigned int width = stripped_width(line);
        rows += (cols == 0) ? 1 : std::max(1u, (width + cols - 1) / cols);
    }
    return rows;
}


std::ostream& operator<<(std::ostream& s, TermCtl::Modifier v)
{
    using Mod = TermCtl::Modifier;
    if (v.flags == 0) {
        s << "None";
        return s;
    }
    if (v.flags & Mod::Shift)  s << "Shift";
    if (v.flags & Mod::Ctrl)   s << "Ctrl";
    if (v.flags & Mod::Alt)    s << "Alt";
    if (v.flags & Mod::Meta)   s << "Meta";
    return s;
}


auto TermCtl::Modifier::normalized() const -> Modifier
{
    Modifier res;
    if (flags & Ctrl)
        res.set_ctrl();
    if (flags & (Alt | Meta))
        res.set_alt();
    return res;
}


auto TermCtl::decode_input(std::string_view input_buffer) -> DecodedInput
{
    if (input_buffer.empty())
        return {};

    // Lookup escape sequences
    {
        const auto decoded = TermInputSeq::lookup(input_buffer);
        if (decoded.input_len != 0)
            return decoded;
    }

    // Special handling of ESC
    Modifier mod;
    unsigned offset = 0;
    if (input_buffer[0] == '\x1b') {
        if (input_buffer.size() == 1)   // ESC
            return {1, Key::Escape};
        // ESC + <seq>
        auto decoded = TermInputSeq::lookup(input_buffer.substr(1));
        if (decoded.input_len != 0) {
            decoded.input_len += 1;
            decoded.mod.set_alt();
            return decoded;
        }
        // ESC + ESC
        if (input_buffer[1] == '\x1b') {
            mod.set_alt();
            return {2, Key::Escape, mod};
        }
        // ESC + <char>
        // remember Alt, continue to UTF-8 with offset
        mod.set_alt();
        offset = 1;
    }
    if (uint8_t(input_buffer[offset]) < 32) {
        // Ctrl + <char>
        mod.set_ctrl();
        return {uint16_t(offset + 1), Key::UnicodeChar, mod,
                char32_t(tolower('@' + input_buffer[offset]))};
    }

    // UTF-8
    const auto [len, unicode] = utf8_codepoint_and_length(input_buffer.substr(offset));
    if (len > 0)
        return {uint16_t(len + offset), Key::UnicodeChar, mod, unicode};
    if (len == 0)
        return {};  // incomplete UTF-8 char
    assert(len == -1);
    return {uint16_t(1 + offset)};  // consume the first byte of corrupted UTF-8
}


auto TermCtl::decode_seq(std::string_view input_buffer) -> ControlSequence
{
    // Control Sequence Introducer
    if (input_buffer.starts_with(CSI)) {
        input_buffer = input_buffer.substr(2);
    } else if (input_buffer.starts_with(CSI8)) {
        input_buffer = input_buffer.substr(1);
    } else {
        // no known introducer
        return {};
    }

    ControlSequence res;
    int arg = -1;
    for (const auto c : input_buffer) {
        ++ res.input_len;
        if (isdigit(c)) {
            if (arg == -1)
                arg = c - '0';
            else
                arg = 10 * arg + (c - '0');
            continue;
        }
        if (c == ';') {
            res.par.push_back(arg);
            arg = -1;
            continue;
        }
        if (c >= '\x40' && c <= '\x7e') {
            // final byte
            res.fun = c;
            if (arg != -1)
                res.par.push_back(arg);
            return res;
        }
        break;
    }
    // parse error or input too short
    return {};
}


std::string TermCtl::query(std::string_view request, TermCtl& tin)
{
    // Don't send escape sequences to pipes. The response comes via `tin`,
    // so that has to be a terminal, too (otherwise, we'd consume piped data).
    if (!is_tty() || !tin.is_tty())
        return {};

    std::string res;
    tin.with_raw_mode([this, request, &tin, &res] {
        write_raw(request);
        res = tin.input(std::chrono::milliseconds{100});
    });
    return res;
}


std::pair<int, int> TermCtl::get_cursor_position(TermCtl& tin)
{
    const auto res = query(request_cursor_position().seq(), tin);
    const auto seq = decode_seq(res);
    if (seq.input_len != 0 && seq.fun == 'R' && seq.par.size() == 2)
        return {seq.par[0] - 1, seq.par[1] - 1};
    return {-1, -1};
}


} // namespace xci::core
