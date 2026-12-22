/*
 * ============================================================================
 *  LINUX SYSTEM ADMINISTRATION AND PROCESS MANAGEMENT TOOLKIT
 * ============================================================================
 *  Course     : Operating Systems (Major Project)
 *  University : City University of Science & Information Technology
 *  Department : Computer Science
 *
 *  Group members
 *     16281  Adil Khan
 *     17180  Hamza Momand
 *     N/A    Umair Khan        (edit TEAM[] below if a roll number is needed)
 *
 *  Build  : g++ -Wall -Wextra -o toolkit main.cpp
 *  Run    : ./toolkit
 *
 *  What this program is
 *  --------------------
 *  One menu-driven application that ties together the main Operating Systems
 *  ideas from the course: system monitoring, process management, file handling,
 *  fork()/exec()/wait()/waitpid(), orphan and zombie processes, and file
 *  permissions.
 *
 *  Design rules we followed
 *  ------------------------
 *   1. Modules 4, 5 and 6 call fork(), exec*(), wait(), waitpid() and exit()
 *      DIRECTLY. We never start them through system() or a shell.
 *   2. Modules 1-3 and 7 use direct system calls (stat, mkdir, chmod,
 *      sysinfo, statvfs ...). popen() is used only for fixed commands such as
 *      "ps", never with raw user input, so no shell-injection is possible.
 *   3. Every file path typed by the user is checked by validPath(): absolute
 *      paths, "..", and symlinks that point outside the project directory are
 *      rejected. All file operations therefore stay inside the working dir.
 *   4. Nothing is hardcoded: user name, memory, disk, PIDs ... are all read
 *      from the running system.
 *   5. Every operation is appended to toolkit_log.txt with a timestamp.
 * ============================================================================
 */

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <climits>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include <dirent.h>
#include <fcntl.h>
#include <grp.h>
#include <pwd.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/sysinfo.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>

using namespace std;

// ----------------------------------------------------------------------------
//  Global settings
// ----------------------------------------------------------------------------
static string g_root;                         // real path of the working directory
static const char *LOG_FILE   = "toolkit_log.txt";
static const char *BACKUP_DIR = "Backup";
static const char *RECORD_DIR = "StudentRecords";

struct Member { const char *roll; const char *name; };
static const Member TEAM[] = {
    {"16281", "Adil Khan"},
    {"17180", "Hamza Momand"},
    {"N/A",   "Umair Khan"}
};

// ============================================================================
//  SECTION 1 - SMALL UTILITIES (logging, input, output)
// ============================================================================

// Current date/time as text.
static string nowStr(const char *fmt = "%Y-%m-%d %H:%M:%S") {
    time_t t = time(nullptr);
    struct tm tmv;
    localtime_r(&t, &tmv);
    char buf[64];
    strftime(buf, sizeof buf, fmt, &tmv);
    return buf;
}

// Execution log (Advanced feature 4). The file is opened, written and closed
// on every call. That way no buffered data is duplicated when we fork().
static void logOp(const string &msg) {
    int fd = open(LOG_FILE, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd < 0) return;
    string line = "[" + nowStr() + "] " + msg + "\n";
    ssize_t r = write(fd, line.c_str(), line.size());
    (void)r;
    close(fd);
}

// Write a whole line with one write() call. When several processes print at
// the same time this keeps their lines from being mixed up in the middle.
static void say(const string &s) {
    size_t off = 0;
    while (off < s.size()) {
        ssize_t n = write(STDOUT_FILENO, s.data() + off, s.size() - off);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        off += static_cast<size_t>(n);
    }
}

static string trim(const string &s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

// Read one line from the keyboard. If the input stream is closed (Ctrl+D or
// end of a piped file) we leave cleanly instead of looping forever.
static string ask(const string &prompt) {
    cout << prompt << flush;
    string line;
    if (!getline(cin, line)) {
        cout << "\n[Input closed - leaving the toolkit]" << endl;
        logOp("Input stream closed - toolkit exiting");
        exit(0);
    }
    return trim(line);
}

// Convert text to a positive number. Rejects letters, signs, empty input and
// anything absurdly long, which handles all "non-numeric input" cases.
static bool parsePositive(const string &s, long &out) {
    if (s.empty() || s.size() > 9) return false;
    for (unsigned char c : s)
        if (!isdigit(c)) return false;
    out = strtol(s.c_str(), nullptr, 10);
    return true;
}

// Read a menu choice in [lo, hi]. Returns -1 (after printing a message) when
// the input is not a valid choice, so the caller can simply show the menu again.
static int readChoice(const string &prompt, int lo, int hi) {
    string s = ask(prompt);
    long v = 0;
    if (!parsePositive(s, v)) {
        cout << "Invalid input '" << s << "'. Please enter a NUMBER between "
             << lo << " and " << hi << "." << endl;
        logOp("Invalid (non-numeric) menu input: '" + s + "'");
        return -1;
    }
    if (v < lo || v > hi) {
        cout << "Invalid choice " << v << ". Please choose between " << lo
             << " and " << hi << "." << endl;
        logOp("Invalid menu choice: " + s);
        return -1;
    }
    return static_cast<int>(v);
}

static bool confirm(const string &prompt) {
    string s = ask(prompt);
    transform(s.begin(), s.end(), s.begin(),
              [](unsigned char c) { return static_cast<char>(tolower(c)); });
    return s == "y" || s == "yes";
}

// "Press Enter" pause so the result stays visible before the menu redraws.
// Set TOOLKIT_NOPAUSE=1 to skip it (handy for scripted test runs).
static void pauseEnter() {
    if (getenv("TOOLKIT_NOPAUSE")) return;
    ask("\nPress Enter to continue...");
}

static void banner(const string &title) {
    cout << "\n-------- " << title << " --------" << endl;
}

// Run a FIXED shell command and capture its output (used only for ps etc.).
static string runCommand(const string &cmd) {
    string result;
    FILE *p = popen(cmd.c_str(), "r");
    if (!p) return "";
    char buf[512];
    while (fgets(buf, sizeof buf, p)) result += buf;
    pclose(p);
    return result;
}

// ============================================================================
//  SECTION 2 - PATH SAFETY AND FILE HELPERS
// ============================================================================

// True if a resolved (real) path is the project root or lives under it.
static bool insideRoot(const string &real) {
    return real == g_root || real.compare(0, g_root.size() + 1, g_root + "/") == 0;
}

// Checks that a user-supplied path is allowed. Prints the reason when it is not.
//   * must be relative (no leading '/')
//   * may not contain ".." components or control characters
//   * its directory, and the file itself if it exists, must resolve to a place
//     inside the project directory (this also blocks symlink escapes)
static bool validPath(string &rel, bool mustExist) {
    while (rel.size() > 1 && rel.back() == '/') rel.pop_back();
    string why;

    if (rel.empty()) {
        why = "Name cannot be empty.";
    } else if (rel.size() >= PATH_MAX) {
        why = "Name is too long.";
    } else if (rel[0] == '/') {
        why = "Absolute paths are not allowed. Stay inside the project directory.";
    } else {
        for (unsigned char c : rel)
            if (iscntrl(c)) { why = "Name contains control characters."; break; }
        if (why.empty()) {
            stringstream ss(rel);
            string comp;
            while (getline(ss, comp, '/'))
                if (comp == "..") { why = "'..' is not allowed. Stay inside the project directory."; break; }
        }
    }

    if (why.empty()) {
        size_t pos = rel.rfind('/');
        string parent = (pos == string::npos) ? "." : rel.substr(0, pos);
        char buf[PATH_MAX];
        if (!realpath(parent.c_str(), buf)) {
            why = "Directory '" + parent + "' does not exist.";
        } else if (!insideRoot(buf)) {
            why = "That location is outside the project directory.";
        } else {
            struct stat st;
            if (lstat(rel.c_str(), &st) == 0) {
                if (!realpath(rel.c_str(), buf))
                    why = "'" + rel + "' is a broken link.";
                else if (!insideRoot(buf))
                    why = "'" + rel + "' points outside the project directory.";
            } else if (mustExist) {
                why = "'" + rel + "' was not found.";
            }
        }
    }

    if (!why.empty()) {
        cout << "Error: " << why << endl;
        return false;
    }
    return true;
}

// Ask for a path and validate it in one step.
static bool askPath(const string &prompt, bool mustExist, string &out) {
    out = ask(prompt);
    return validPath(out, mustExist);
}

static bool pathExists(const string &p) {
    struct stat st;
    return lstat(p.c_str(), &st) == 0;
}

static bool isDirectory(const string &p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

static string baseName(const string &p) {
    size_t pos = p.rfind('/');
    return pos == string::npos ? p : p.substr(pos + 1);
}

// "rwxr-xr-x" style text for a mode.
static string permString(mode_t m) {
    static const char *r = "rwxrwxrwx";
    string s(9, '-');
    for (int i = 0; i < 9; i++)
        if (m & (1u << (8 - i))) s[static_cast<size_t>(i)] = r[i];
    if (m & S_ISUID) s[2] = (m & S_IXUSR) ? 's' : 'S';
    if (m & S_ISGID) s[5] = (m & S_IXGRP) ? 's' : 'S';
    if (m & S_ISVTX) s[8] = (m & S_IXOTH) ? 't' : 'T';
    return s;
}

// Octal text such as "644" or "755".
static string octalPerm(mode_t m) {
    char b[16];
    snprintf(b, sizeof b, "%03o", static_cast<unsigned>(m & 07777));
    return b;
}

static char typeChar(mode_t m) {
    if (S_ISDIR(m)) return 'd';
    if (S_ISLNK(m)) return 'l';
    if (S_ISREG(m)) return '-';
    if (S_ISCHR(m)) return 'c';
    if (S_ISBLK(m)) return 'b';
    if (S_ISFIFO(m)) return 'p';
    if (S_ISSOCK(m)) return 's';
    return '?';
}

static string typeName(mode_t m) {
    if (S_ISDIR(m)) return "directory";
    if (S_ISLNK(m)) return "symbolic link";
    if (S_ISREG(m)) return "regular file";
    if (S_ISCHR(m)) return "character device";
    if (S_ISBLK(m)) return "block device";
    if (S_ISFIFO(m)) return "FIFO / pipe";
    if (S_ISSOCK(m)) return "socket";
    return "unknown";
}

static string userName(uid_t uid) {
    struct passwd *pw = getpwuid(uid);
    return pw ? pw->pw_name : to_string(uid);
}

static string groupName(gid_t gid) {
    struct group *gr = getgrgid(gid);
    return gr ? gr->gr_name : to_string(gid);
}

static string timeText(time_t t) {
    struct tm tmv;
    localtime_r(&t, &tmv);
    char buf[64];
    strftime(buf, sizeof buf, "%Y-%m-%d %H:%M:%S", &tmv);
    return buf;
}

// Copy a regular file with open/read/write. overwrite=false uses O_EXCL so an
// existing destination is never touched. Handles partial writes and EINTR.
static bool copyFileRaw(const string &src, const string &dst, bool overwrite, string &err) {
    int in = open(src.c_str(), O_RDONLY);
    if (in < 0) { err = string("cannot open source: ") + strerror(errno); return false; }

    struct stat st;
    if (fstat(in, &st) < 0) { err = strerror(errno); close(in); return false; }
    if (!S_ISREG(st.st_mode)) { err = "source is not a regular file"; close(in); return false; }

    // Make sure we are not copying a file onto itself (O_TRUNC would wipe it).
    struct stat ds;
    if (stat(dst.c_str(), &ds) == 0 && ds.st_dev == st.st_dev && ds.st_ino == st.st_ino) {
        err = "source and destination are the same file";
        close(in);
        return false;
    }

    int flags = O_WRONLY | O_CREAT | (overwrite ? O_TRUNC : O_EXCL);
    int out = open(dst.c_str(), flags, st.st_mode & 0777);
    if (out < 0) {
        err = (errno == EEXIST) ? "destination already exists" : strerror(errno);
        close(in);
        return false;
    }

    char buf[8192];
    ssize_t n;
    bool ok = true;
    while ((n = read(in, buf, sizeof buf)) > 0) {
        ssize_t off = 0;
        while (off < n) {
            ssize_t w = write(out, buf + off, static_cast<size_t>(n - off));
            if (w < 0) {
                if (errno == EINTR) continue;
                err = strerror(errno);
                ok = false;
                break;
            }
            off += w;
        }
        if (!ok) break;
    }
    if (n < 0 && ok) { err = strerror(errno); ok = false; }
    close(in);
    if (close(out) < 0 && ok) { err = strerror(errno); ok = false; }
    return ok;
}

// wait for one specific child, retrying if a signal interrupts us.
static pid_t waitFor(pid_t pid, int *status, int options = 0) {
    pid_t r;
    do { r = waitpid(pid, status, options); } while (r < 0 && errno == EINTR);
    return r;
}

// Turn a wait() status word into readable text.
static string describeStatus(int st) {
    if (WIFEXITED(st))
        return "exited normally with exit code " + to_string(WEXITSTATUS(st));
    if (WIFSIGNALED(st))
        return "killed by signal " + to_string(WTERMSIG(st)) + " (" + strsignal(WTERMSIG(st)) + ")";
    return "ended in an unknown way";
}

// ============================================================================
//  SECTION 3 - PROCESS TABLE HELPERS (reads /proc directly)
// ============================================================================
struct ProcInfo {
    pid_t pid;
    pid_t ppid;
    char  state;
    string name;
};

// Parse /proc/<pid>/stat. The command name sits inside (...) and may itself
// contain spaces or brackets, so we look for the FIRST '(' and the LAST ')'.
static bool readProc(pid_t pid, ProcInfo &p) {
    ifstream f("/proc/" + to_string(pid) + "/stat");
    string line;
    if (!getline(f, line)) return false;
    size_t lp = line.find('('), rp = line.rfind(')');
    if (lp == string::npos || rp == string::npos || rp + 2 >= line.size()) return false;
    p.pid = pid;
    p.name = line.substr(lp + 1, rp - lp - 1);
    istringstream iss(line.substr(rp + 2));
    char st = '?';
    long pp = 0;
    iss >> st >> pp;
    p.state = st;
    p.ppid = static_cast<pid_t>(pp);
    return true;
}

static vector<ProcInfo> scanProcesses() {
    vector<ProcInfo> all;
    DIR *d = opendir("/proc");
    if (!d) return all;
    struct dirent *e;
    while ((e = readdir(d)) != nullptr) {
        long v;
        if (!parsePositive(e->d_name, v)) continue;
        ProcInfo p;
        if (readProc(static_cast<pid_t>(v), p)) all.push_back(p);
    }
    closedir(d);
    sort(all.begin(), all.end(), [](const ProcInfo &a, const ProcInfo &b) { return a.pid < b.pid; });
    return all;
}

static string procName(pid_t pid) {
    ProcInfo p;
    return readProc(pid, p) ? p.name : "unknown";
}

static string stateName(char c) {
    switch (c) {
        case 'R': return "Running";
        case 'S': return "Sleeping";
        case 'D': return "Disk sleep (uninterruptible)";
        case 'Z': return "Zombie (terminated, not yet reaped)";
        case 'T': return "Stopped";
        case 't': return "Tracing stop";
        case 'I': return "Idle";
        case 'X': return "Dead";
        default:  return "Unknown";
    }
}

// ============================================================================
//  SECTION 4 - SYSTEM RESOURCE HELPERS (shared by Module 1 and Advanced)
// ============================================================================
static long meminfoKB(const string &key) {
    ifstream f("/proc/meminfo");
    string line;
    while (getline(f, line)) {
        if (line.compare(0, key.size(), key) == 0) {
            istringstream iss(line.substr(key.size()));
            long v = 0;
            iss >> v;
            return v;
        }
    }
    return -1;
}

static string cpuModel() {
    ifstream f("/proc/cpuinfo");
    string line;
    while (getline(f, line)) {
        if (line.compare(0, 10, "model name") == 0 || line.compare(0, 8, "Hardware") == 0 ||
            line.compare(0, 5, "Model") == 0) {
            size_t c = line.find(':');
            if (c != string::npos) return trim(line.substr(c + 1));
        }
    }
    string out = trim(runCommand("lscpu 2>/dev/null | grep -m1 'Model name' | cut -d: -f2"));
    return out.empty() ? "Unknown CPU" : out;
}

static string osName() {
    ifstream f("/etc/os-release");
    string line;
    while (getline(f, line)) {
        if (line.compare(0, 12, "PRETTY_NAME=") == 0) {
            string v = line.substr(12);
            v.erase(remove(v.begin(), v.end(), '"'), v.end());
            return v;
        }
    }
    struct utsname u;
    return uname(&u) == 0 ? u.sysname : "Linux";
}

static string humanKB(long kb) {
    char b[64];
    if (kb >= 1024L * 1024L) snprintf(b, sizeof b, "%.2f GB", kb / 1048576.0);
    else                     snprintf(b, sizeof b, "%.1f MB", kb / 1024.0);
    return b;
}

static string uptimeText(long sec) {
    long d = sec / 86400, h = (sec % 86400) / 3600, m = (sec % 3600) / 60, s = sec % 60;
    ostringstream o;
    if (d) o << d << " day(s), ";
    o << h << " hour(s), " << m << " minute(s), " << s << " second(s)";
    return o.str();
}

static long uptimeSeconds() {
    struct sysinfo si;
    return sysinfo(&si) == 0 ? si.uptime : -1;
}

struct MemStat { long totalKB, availKB, usedKB; double pct; };
static MemStat memoryStats() {
    MemStat m{};
    m.totalKB = meminfoKB("MemTotal:");
    m.availKB = meminfoKB("MemAvailable:");
    if (m.totalKB <= 0 || m.availKB < 0) {            // fall back to sysinfo()
        struct sysinfo si;
        if (sysinfo(&si) == 0) {
            m.totalKB = static_cast<long>(si.totalram / 1024 * si.mem_unit);
            m.availKB = static_cast<long>((si.freeram + si.bufferram) / 1024 * si.mem_unit);
        }
    }
    m.usedKB = m.totalKB - m.availKB;
    m.pct = m.totalKB > 0 ? 100.0 * static_cast<double>(m.usedKB) / static_cast<double>(m.totalKB) : 0;
    return m;
}

struct DiskStat { unsigned long long totalB, usedB, availB; double pct; bool ok; };
static DiskStat diskStats(const string &path) {
    DiskStat d{};
    struct statvfs sv;
    if (statvfs(path.c_str(), &sv) != 0) return d;
    unsigned long long fr = sv.f_frsize;
    d.totalB = sv.f_blocks * fr;
    d.usedB  = (sv.f_blocks - sv.f_bfree) * fr;
    d.availB = sv.f_bavail * fr;
    unsigned long long denom = d.usedB + d.availB;     // same formula df uses
    d.pct = denom ? 100.0 * static_cast<double>(d.usedB) / static_cast<double>(denom) : 0;
    d.ok = true;
    return d;
}

static string gbText(unsigned long long bytes) {
    char b[32];
    snprintf(b, sizeof b, "%.2f GB", static_cast<double>(bytes) / 1073741824.0);
    return b;
}

// ============================================================================
//  MODULE 1 - SYSTEM INFORMATION AND MONITORING
// ============================================================================
static void moduleSystemInfo() {
    banner("SYSTEM INFORMATION");
    struct utsname u;
    uname(&u);
    MemStat m = memoryStats();
    DiskStat d = diskStats(g_root);
    double load[3] = {0, 0, 0};
    getloadavg(load, 3);

    cout << "Username          : " << userName(getuid()) << endl;
    cout << "Operating System  : " << osName() << " (kernel " << u.release << ", " << u.machine << ")" << endl;
    cout << "Hostname          : " << u.nodename << endl;
    cout << "Date and Time     : " << nowStr("%A, %d %B %Y  %H:%M:%S") << endl;
    cout << "CPU Information   : " << cpuModel() << " [" << sysconf(_SC_NPROCESSORS_ONLN) << " core(s) online]" << endl;
    cout << "Load Average      : " << load[0] << ", " << load[1] << ", " << load[2] << "  (1, 5, 15 min)" << endl;

    char line[160];
    snprintf(line, sizeof line, "%s used of %s (%.1f%%), %s available",
             humanKB(m.usedKB).c_str(), humanKB(m.totalKB).c_str(), m.pct, humanKB(m.availKB).c_str());
    cout << "Memory Usage      : " << line << endl;

    if (d.ok) {
        snprintf(line, sizeof line, "%.0f%%  (%s used of %s, %s free)", d.pct,
                 gbText(d.usedB).c_str(), gbText(d.totalB).c_str(), gbText(d.availB).c_str());
        cout << "Disk Usage        : " << line << endl;
    } else {
        cout << "Disk Usage        : unavailable (" << strerror(errno) << ")" << endl;
    }
    cout << "System Uptime     : " << uptimeText(uptimeSeconds()) << endl;
    cout << "\nSystem information displayed successfully!" << endl;
    logOp("Module 1: displayed system information");
}

// ============================================================================
//  MODULE 2 - PROCESS MONITORING AND MANAGEMENT
// ============================================================================
static void displayProcesses() {
    string s = ask("How many processes to show (5-100, Enter = 20): ");
    long n = 20;
    if (!s.empty() && (!parsePositive(s, n) || n < 5 || n > 100)) {
        cout << "Invalid number. Please enter a value from 5 to 100." << endl;
        logOp("Module 2: invalid process count '" + s + "'");
        return;
    }
    // Fixed command, no user text inside it, so popen() is safe here.
    string cmd = "ps -eo pid,ppid,user:12,stat,pcpu,pmem,comm --sort=-pcpu | head -n " + to_string(n + 1);
    string out = runCommand(cmd);
    if (out.empty()) {
        cout << "Error: could not run 'ps'." << endl;
        logOp("Module 2: ps failed");
        return;
    }
    cout << "\nTop " << n << " processes by CPU usage:\n" << out;
    cout << "\nTotal processes on the system: " << scanProcesses().size() << endl;
    logOp("Module 2: displayed running processes");
}

static void searchProcess() {
    string name = ask("Enter process name: ");
    if (name.empty() || name.size() > 64) {
        cout << "Error: process name must be 1 to 64 characters." << endl;
        return;
    }
    string lower = name;
    transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(tolower(c)); });

    int found = 0;
    for (const ProcInfo &p : scanProcesses()) {
        string pn = p.name;
        transform(pn.begin(), pn.end(), pn.begin(), [](unsigned char c) { return static_cast<char>(tolower(c)); });
        if (pn.find(lower) == string::npos) continue;
        if (!found) cout << "Process Found!" << endl;
        found++;
        cout << "Process ID: " << p.pid << "   (name: " << p.name << ", parent: " << p.ppid << ")" << endl;
    }
    if (!found) {
        cout << "No process named '" << name << "' is running." << endl;
        logOp("Module 2: search '" + name + "' - not found");
    } else {
        cout << found << " matching process(es)." << endl;
        logOp("Module 2: search '" + name + "' - " + to_string(found) + " found");
    }
}

static void terminateProcess() {
    string s = ask("Enter PID to terminate: ");
    long v;
    if (!parsePositive(s, v) || v == 0) {
        cout << "Invalid PID. A PID is a positive whole number." << endl;
        logOp("Module 2: invalid PID '" + s + "'");
        return;
    }
    pid_t pid = static_cast<pid_t>(v);

    // Safety rules: never touch init, ourselves, or the shell that launched us.
    if (pid <= 1)          { cout << "Refused: PID " << pid << " is a protected system process." << endl; return; }
    if (pid == getpid())   { cout << "Refused: that is this toolkit itself." << endl; return; }
    if (pid == getppid())  { cout << "Refused: that is the shell/terminal that started this toolkit." << endl; return; }

    if (kill(pid, 0) < 0) {                        // signal 0 = "does it exist, may I signal it?"
        if (errno == ESRCH) cout << "Error: process " << pid << " does not exist." << endl;
        else if (errno == EPERM) cout << "Error: permission denied. Process " << pid << " belongs to another user." << endl;
        else cout << "Error: " << strerror(errno) << endl;
        logOp("Module 2: terminate " + to_string(pid) + " - cannot signal: " + strerror(errno));
        return;
    }
    ProcInfo pi;
    if (readProc(pid, pi))
        cout << "Selected: PID " << pi.pid << ", name '" << pi.name << "', state " << pi.state << " (" << stateName(pi.state) << ")" << endl;
    if (!confirm("Send SIGTERM to this process? (y/n): ")) {
        cout << "Cancelled. Nothing was terminated." << endl;
        logOp("Module 2: terminate " + to_string(pid) + " cancelled");
        return;
    }
    if (kill(pid, SIGTERM) < 0) {
        cout << "Could not terminate process " << pid << ": " << strerror(errno) << endl;
        logOp("Module 2: SIGTERM " + to_string(pid) + " failed: " + strerror(errno));
        return;
    }
    for (int i = 0; i < 30; i++) {                 // wait up to 3 seconds
        usleep(100000);
        ProcInfo q;
        if (!readProc(pid, q) || q.state == 'Z') {
            cout << "Process " << pid << " terminated successfully." << endl;
            logOp("Module 2: process " + to_string(pid) + " terminated with SIGTERM");
            return;
        }
    }
    cout << "Process " << pid << " ignored SIGTERM and is still running." << endl;
    if (confirm("Force kill with SIGKILL? (y/n): ")) {
        if (kill(pid, SIGKILL) == 0) {
            usleep(300000);
            cout << "SIGKILL sent. Process " << pid << " terminated." << endl;
            logOp("Module 2: process " + to_string(pid) + " terminated with SIGKILL");
        } else {
            cout << "SIGKILL failed: " << strerror(errno) << endl;
        }
    }
}

static void showOwnIds() {
    cout << "This toolkit  -> PID: " << getpid() << ", Parent PID: " << getppid() << " (" << procName(getppid()) << ")" << endl;
    cout << "User ID (UID) : " << getuid() << " (" << userName(getuid()) << "), Group ID (GID): " << getgid() << endl;
    cout << "Process group : " << getpgrp() << ", Session ID: " << getsid(0) << endl;
    logOp("Module 2: displayed own process IDs");
}

static void moduleProcessMonitoring() {
    while (true) {
        banner("PROCESS MONITORING");
        cout << "1. Display Running Processes\n2. Search for a Process\n3. Terminate a Process\n"
                "4. Display Process IDs of this Toolkit\n5. Back to Main Menu" << endl;
        int c = readChoice("Enter choice: ", 1, 5);
        if (c < 0) continue;
        if (c == 5) return;
        if (c == 1) displayProcesses();
        else if (c == 2) searchProcess();
        else if (c == 3) terminateProcess();
        else showOwnIds();
        pauseEnter();
    }
}

// ============================================================================
//  MODULE 3 - FILE AND DIRECTORY MANAGEMENT
// ============================================================================
static void createFile() {
    string f;
    if (!askPath("Enter file name: ", false, f)) return;
    int fd = open(f.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0644);   // O_EXCL = fail if it exists
    if (fd < 0) {
        if (errno == EEXIST) cout << "Error: '" << f << "' already exists. Choose a different name." << endl;
        else cout << "Error: could not create file: " << strerror(errno) << endl;
        logOp("Module 3: create file '" + f + "' failed: " + strerror(errno));
        return;
    }
    string text = ask("Enter first line of text (Enter = empty file): ");
    if (!text.empty()) {
        text += "\n";
        ssize_t w = write(fd, text.c_str(), text.size());
        (void)w;
    }
    close(fd);
    cout << "File created successfully!" << endl;
    logOp("Module 3: created file '" + f + "'");
}

static void createDirectory() {
    string d;
    if (!askPath("Enter directory name: ", false, d)) return;
    if (mkdir(d.c_str(), 0755) < 0) {
        if (errno == EEXIST) cout << "Error: '" << d << "' already exists." << endl;
        else cout << "Error: could not create directory: " << strerror(errno) << endl;
        logOp("Module 3: mkdir '" + d + "' failed: " + strerror(errno));
        return;
    }
    cout << "Directory created successfully!" << endl;
    logOp("Module 3: created directory '" + d + "'");
}

static void copyFileMenu() {
    string src, dst;
    if (!askPath("Enter source file: ", true, src)) return;
    if (!askPath("Enter destination (file or directory): ", false, dst)) return;
    if (isDirectory(dst)) dst += "/" + baseName(src);        // copying INTO a directory
    bool overwrite = false;
    if (pathExists(dst)) {
        cout << "'" << dst << "' already exists." << endl;
        if (!confirm("Overwrite it? (y/n): ")) { cout << "Copy cancelled." << endl; return; }
        overwrite = true;
    }
    string err;
    if (!copyFileRaw(src, dst, overwrite, err)) {
        cout << "Error: copy failed - " << err << endl;
        logOp("Module 3: copy '" + src + "' -> '" + dst + "' failed: " + err);
        return;
    }
    cout << "File copied successfully to '" << dst << "'!" << endl;
    logOp("Module 3: copied '" + src + "' to '" + dst + "'");
}

static void renameFileMenu() {
    string src, dst;
    if (!askPath("Enter current name: ", true, src)) return;
    if (!askPath("Enter new name or target directory: ", false, dst)) return;
    if (isDirectory(dst)) dst += "/" + baseName(src);
    if (pathExists(dst)) {
        cout << "Error: '" << dst << "' already exists. Rename cancelled so nothing is overwritten." << endl;
        logOp("Module 3: rename to existing name '" + dst + "' refused");
        return;
    }
    if (rename(src.c_str(), dst.c_str()) < 0) {
        cout << "Error: rename failed: " << strerror(errno) << endl;
        logOp("Module 3: rename '" + src + "' failed: " + strerror(errno));
        return;
    }
    cout << "Renamed/moved '" << src << "' -> '" << dst << "' successfully!" << endl;
    logOp("Module 3: renamed '" + src + "' to '" + dst + "'");
}

static void deleteFileMenu() {
    string f;
    if (!askPath("Enter file to delete: ", true, f)) return;
    char buf[PATH_MAX];
    if (realpath(f.c_str(), buf) && string(buf) == g_root) {
        cout << "Refused: that is the project directory itself." << endl;
        return;
    }
    bool dir = isDirectory(f);
    if (!confirm(string("Really delete ") + (dir ? "directory '" : "file '") + f + "'? (y/n): ")) {
        cout << "Delete cancelled." << endl;
        return;
    }
    int r = dir ? rmdir(f.c_str()) : unlink(f.c_str());      // rmdir only removes EMPTY directories
    if (r < 0) {
        cout << "Error: could not delete: " << strerror(errno)
             << (dir && errno == ENOTEMPTY ? " (empty it first)" : "") << endl;
        logOp("Module 3: delete '" + f + "' failed: " + strerror(errno));
        return;
    }
    cout << (dir ? "Directory" : "File") << " deleted successfully!" << endl;
    logOp("Module 3: deleted '" + f + "'");
}

static void listFiles() {
    string d = ask("Enter directory (Enter = current): ");
    if (d.empty()) d = ".";
    if (!validPath(d, true)) return;
    if (!isDirectory(d)) { cout << "Error: '" << d << "' is not a directory." << endl; return; }
    DIR *dir = opendir(d.c_str());
    if (!dir) { cout << "Error: cannot open directory: " << strerror(errno) << endl; return; }
    vector<string> names;
    struct dirent *e;
    while ((e = readdir(dir)) != nullptr) {
        string n = e->d_name;
        if (n != "." && n != "..") names.push_back(n);
    }
    closedir(dir);
    sort(names.begin(), names.end());

    cout << "\nContents of '" << d << "' (" << names.size() << " item(s)):" << endl;
    cout << "Type Permissions Octal  Size(B)  Modified             Name" << endl;
    for (const string &n : names) {
        struct stat st;
        string full = (d == ".") ? n : d + "/" + n;
        if (lstat(full.c_str(), &st) < 0) continue;
        char line[256];
        snprintf(line, sizeof line, "  %c  %-11s %-6s %8lld  %-19s  %s%s", typeChar(st.st_mode),
                 permString(st.st_mode).c_str(), octalPerm(st.st_mode).c_str(),
                 static_cast<long long>(st.st_size), timeText(st.st_mtime).c_str(), n.c_str(),
                 S_ISDIR(st.st_mode) ? "/" : "");
        cout << line << endl;
    }
    logOp("Module 3: listed directory '" + d + "'");
}

static void showFileInfo() {
    string f;
    if (!askPath("Enter file or directory name: ", true, f)) return;
    struct stat st;
    if (lstat(f.c_str(), &st) < 0) { cout << "Error: " << strerror(errno) << endl; return; }
    cout << "\nFile information for '" << f << "'" << endl;
    cout << "  Type         : " << typeName(st.st_mode) << endl;
    cout << "  Size         : " << st.st_size << " bytes (" << st.st_blocks << " blocks of 512 B)" << endl;
    cout << "  Permissions  : " << octalPerm(st.st_mode) << "  (" << typeChar(st.st_mode) << permString(st.st_mode) << ")" << endl;
    cout << "  Owner / Group: " << userName(st.st_uid) << " / " << groupName(st.st_gid) << endl;
    cout << "  Inode        : " << st.st_ino << "   Hard links: " << st.st_nlink << endl;
    cout << "  Last access  : " << timeText(st.st_atime) << endl;
    cout << "  Last modify  : " << timeText(st.st_mtime) << endl;
    cout << "  Last change  : " << timeText(st.st_ctime) << endl;
    logOp("Module 3: displayed file info for '" + f + "'");
}

static void moduleFileManagement() {
    while (true) {
        banner("FILE MANAGEMENT");
        cout << "1. Create File\n2. Create Directory\n3. Copy File\n4. Rename / Move File\n"
                "5. Delete File\n6. List Files\n7. Display File Information\n8. Back to Main Menu" << endl;
        int c = readChoice("Enter choice: ", 1, 8);
        if (c < 0) continue;
        if (c == 8) return;
        switch (c) {
            case 1: createFile(); break;
            case 2: createDirectory(); break;
            case 3: copyFileMenu(); break;
            case 4: renameFileMenu(); break;
            case 5: deleteFileMenu(); break;
            case 6: listFiles(); break;
            case 7: showFileInfo(); break;
        }
        pauseEnter();
    }
}

// ============================================================================
//  MODULE 4 - PROCESS CREATION USING fork()
// ============================================================================
static void moduleFork() {
    banner("PROCESS CREATION");
    say("Creating child processes...\n");
    logOp("Module 4: fork demo started");
    pid_t parentPid = getpid();
    say("Parent PID: " + to_string(parentPid) + "\n");

    // ---- Child 1 : CPU task (sum of squares) -------------------------------
    pid_t c1 = fork();
    if (c1 < 0) { say(string("Error: fork() failed: ") + strerror(errno) + "\n"); return; }
    if (c1 == 0) {
        say("Child 1 PID: " + to_string(getpid()) + "  (my parent is " + to_string(getppid()) + ")\n");
        unsigned long long sum = 0;
        for (unsigned long long i = 1; i <= 1000000ULL; i++) sum += i * i;
        say("Child 1: sum of squares 1..1000000 = " + to_string(sum) + "\n");
        say("Child 1: Task completed.\n");
        exit(0);
    }

    // ---- Child 2 : different task (count primes) ---------------------------
    pid_t c2 = fork();
    if (c2 < 0) {
        say(string("Error: second fork() failed: ") + strerror(errno) + "\n");
        waitFor(c1, nullptr);                       // do not leave Child 1 as a zombie
        return;
    }
    if (c2 == 0) {
        say("Child 2 PID: " + to_string(getpid()) + "  (my parent is " + to_string(getppid()) + ")\n");
        int primes = 0;
        for (int n = 2; n <= 100000; n++) {
            bool isPrime = true;
            for (int k = 2; k * k <= n; k++)
                if (n % k == 0) { isPrime = false; break; }
            if (isPrime) primes++;
        }
        usleep(300000);
        say("Child 2: prime numbers up to 100000 = " + to_string(primes) + "\n");
        say("Child 2: Task completed.\n");
        exit(0);
    }

    // ---- Parent : its own, different task ---------------------------------
    int entries = 0;
    if (DIR *d = opendir(".")) {
        while (readdir(d)) entries++;
        closedir(d);
    }
    say("Parent: my own task - counted " + to_string(entries) + " entries in the working directory while the children run.\n");

    int st1 = 0, st2 = 0;
    waitFor(c1, &st1);
    say("Parent: Child 1 (PID " + to_string(c1) + ") finished - " + describeStatus(st1) + ".\n");
    waitFor(c2, &st2);
    say("Parent: Child 2 (PID " + to_string(c2) + ") finished - " + describeStatus(st2) + ".\n");
    say("Parent: Both child processes completed.\n");
    logOp("Module 4: created children " + to_string(c1) + " and " + to_string(c2) + ", both completed");
}

// ============================================================================
//  MODULE 5 - PROCESS EXECUTION USING exec()
// ============================================================================
static void moduleExec() {
    banner("PROCESS EXECUTION");
    cout << "1. execlp()  - run 'echo'\n2. execv()   - run '/bin/ls -lh'\n"
            "3. execl()   - run '/bin/date'\n4. Failure demo - exec a program that does not exist\n"
            "5. Back to Main Menu" << endl;
    int c = readChoice("Enter choice: ", 1, 5);
    if (c < 0 || c == 5) return;

    string label;
    if (c == 1) label = "execlp(\"echo\", ...)";
    else if (c == 2) label = "execv(\"/bin/ls\", {\"ls\",\"-lh\"})";
    else if (c == 3) label = "execl(\"/bin/date\", ...)";
    else label = "execl(\"/bin/no_such_program\", ...)";
    logOp("Module 5: exec demo - " + label);

    say("Before exec() call\n");
    say("Parent PID " + to_string(getpid()) + " is creating a child to run " + label + "\n");

    pid_t pid = fork();
    if (pid < 0) { say(string("Error: fork() failed: ") + strerror(errno) + "\n"); return; }

    if (pid == 0) {
        say("Child (PID " + to_string(getpid()) + "): Executing another program...\n");
        if (c == 1) {
            execlp("echo", "echo", "Hello from the executed program!", (char *)nullptr);
        } else if (c == 2) {
            char *args[] = {const_cast<char *>("ls"), const_cast<char *>("-lh"), nullptr};
            execv("/bin/ls", args);
        } else if (c == 3) {
            execl("/bin/date", "date", (char *)nullptr);
        } else {
            execl("/bin/no_such_program", "no_such_program", (char *)nullptr);
        }
        // ---- Only reached if exec FAILED (a successful exec never returns) ----
        say(string("Child: exec() FAILED - ") + strerror(errno) + "\n");
        say("Child: this line runs only because exec() failed. Exiting with code 127.\n");
        exit(127);
    }

    int st = 0;
    waitFor(pid, &st);
    if (WIFEXITED(st) && WEXITSTATUS(st) == 127) {
        say("Parent: the child could not execute the program (exec failed). Handled safely.\n");
        logOp("Module 5: exec failed in child (handled)");
    } else {
        say("Parent: Execution completed. Child " + describeStatus(st) + ".\n");
        logOp("Module 5: exec succeeded - child " + describeStatus(st));
    }
    say("\nWhy do statements after a successful exec() not run?\n"
        "  exec() does not start a new process. It REPLACES the memory image (code, data,\n"
        "  heap and stack) of the calling process with the new program. The old code that\n"
        "  contained our next statement no longer exists in memory, so exec() has nowhere\n"
        "  to return to. It returns (with -1) only when it fails, which is why the error\n"
        "  handling code is placed right after the call.\n");
}

// ============================================================================
//  MODULE 6 - PROCESS TERMINATION AND SYNCHRONIZATION
// ============================================================================

// 6.1  exit(0), exit(1), signal death, waitpid() and exit status
static void demoNormalTermination() {
    banner("NORMAL TERMINATION AND EXIT STATUS");
    logOp("Module 6: termination/exit status demo");
    say("Parent PID " + to_string(getpid()) + " creates three children: exit(0), exit(1) and one killed by a signal.\n");

    pid_t a = fork();
    if (a < 0) { say("Error: fork() failed\n"); return; }
    if (a == 0) {
        say("Child A (PID " + to_string(getpid()) + "): work done, calling exit(0) = success.\n");
        exit(0);
    }
    pid_t b = fork();
    if (b < 0) { say("Error: fork() failed\n"); waitFor(a, nullptr); return; }
    if (b == 0) {
        say("Child B (PID " + to_string(getpid()) + "): something went wrong, calling exit(1) = failure.\n");
        exit(1);
    }
    pid_t c = fork();
    if (c < 0) { say("Error: fork() failed\n"); waitFor(a, nullptr); waitFor(b, nullptr); return; }
    if (c == 0) {
        say("Child C (PID " + to_string(getpid()) + "): sending myself SIGTERM (abnormal end).\n");
        raise(SIGTERM);
        exit(99);                                   // never reached: the signal ends the process first
    }

    int st = 0;
    waitFor(a, &st);                                // waitpid() on a SPECIFIC child
    say("Parent: waitpid(" + to_string(a) + ") -> Child A " + describeStatus(st) + ".\n");
    waitFor(b, &st);
    say("Parent: waitpid(" + to_string(b) + ") -> Child B " + describeStatus(st) + ".\n");
    pid_t any = wait(&st);                          // wait() = ANY child (only C is left)
    say("Parent: wait() returned PID " + to_string(any) + " -> Child C " + describeStatus(st) + ".\n");
    say("Note: WIFEXITED/WEXITSTATUS read a normal exit code; WIFSIGNALED/WTERMSIG read a signal death.\n");
}

// 6.2  Parent waits for the child, then reads its exit status
static void demoSynchronization() {
    banner("PROCESS SYNCHRONIZATION");
    string s = ask("Exit code the child should return (0-255, Enter = 0): ");
    long code = 0;
    if (!s.empty() && (!parsePositive(s, code) || code > 255)) {
        if (s != "0") { cout << "Invalid exit code. Use a number from 0 to 255." << endl; return; }
    }
    logOp("Module 6: synchronization demo, child exit code " + to_string(code));

    pid_t pid = fork();
    if (pid < 0) { say(string("Error: fork() failed: ") + strerror(errno) + "\n"); return; }
    if (pid == 0) {
        say("Child: Performing task...\n");
        sleep(2);
        say("Child: Task completed.\n");
        say("Child: Terminating.\n");
        exit(static_cast<int>(code));
    }
    say("Parent: Waiting for child...\n");
    int st = 0;
    pid_t r = waitFor(pid, &st, WNOHANG);           // non-blocking check first
    if (r == 0) say("Parent: waitpid(WNOHANG) returned 0 - the child is still running, so I will block now.\n");
    waitFor(pid, &st);                              // blocking wait
    say("Parent: Child process finished.\n");
    if (WIFEXITED(st)) say("Child Exit Status: " + to_string(WEXITSTATUS(st)) + "\n");
    else say("Child ended abnormally: " + describeStatus(st) + "\n");
}

// 6.3  Orphan process
//  The toolkit forks a temporary "parent" P. P forks a child C and then exits
//  WITHOUT waiting. C is now an orphan: the kernel gives it a new parent
//  (init/systemd). C reports through a pipe so its output arrives in order.
static void demoOrphan() {
    banner("ORPHAN PROCESS");
    logOp("Module 6: orphan demo");
    int fd[2];
    if (pipe(fd) < 0) { cout << "Error: pipe() failed: " << strerror(errno) << endl; return; }

    pid_t mid = fork();
    if (mid < 0) { cout << "Error: fork() failed" << endl; close(fd[0]); close(fd[1]); return; }

    if (mid == 0) {                                  // ---- temporary parent P ----
        pid_t myPid = getpid();
        pid_t orphan = fork();
        if (orphan < 0) exit(1);
        if (orphan == 0) {                           // ---- the future orphan C ----
            close(fd[0]);
            auto out = [&](const string &s) {
                size_t off = 0;
                while (off < s.size()) {
                    ssize_t n = write(fd[1], s.data() + off, s.size() - off);
                    if (n < 0) { if (errno == EINTR) continue; break; }
                    off += static_cast<size_t>(n);
                }
            };
            out("Orphan (PID " + to_string(getpid()) + "): parent PID BEFORE = " + to_string(getppid()) +
                "  (the temporary parent, PID " + to_string(myPid) + ")\n");
            sleep(3);                                // give P time to exit
            pid_t np = getppid();
            out("Orphan (PID " + to_string(getpid()) + "): parent PID AFTER  = " + to_string(np) +
                "  (" + procName(np) + ")\n");
            out("Orphan: I was adopted by the system's init process. It will reap me when I finish.\n");
            close(fd[1]);
            exit(0);
        }
        close(fd[0]);
        close(fd[1]);
        say("Temporary parent (PID " + to_string(myPid) + "): created child " + to_string(orphan) +
            " and now exiting WITHOUT calling wait().\n");
        sleep(1);                                    // so the 'before' line is accurate
        exit(0);
    }

    close(fd[1]);                                    // toolkit only reads
    int st = 0;
    waitFor(mid, &st);                               // reap the temporary parent (no zombie from it)
    say("Toolkit: temporary parent " + to_string(mid) + " has exited (" + describeStatus(st) + ").\n");
    char buf[512];
    ssize_t n;
    while ((n = read(fd[0], buf, sizeof buf)) > 0 || (n < 0 && errno == EINTR))
        if (n > 0) say(string(buf, static_cast<size_t>(n)));
    close(fd[0]);
    say("Toolkit: the orphan has finished and was cleaned up by its new parent.\n");
}

// 6.4  Zombie process
static void demoZombie() {
    banner("ZOMBIE PROCESS");
    logOp("Module 6: zombie demo");
    pid_t pid = fork();
    if (pid < 0) { say("Error: fork() failed\n"); return; }
    if (pid == 0) {
        say("Child (PID " + to_string(getpid()) + "): finishing immediately with exit(0).\n");
        exit(0);
    }
    say("Parent: created child " + to_string(pid) + ". I will NOT call wait() for 3 seconds.\n");
    sleep(3);

    ProcInfo pi;
    if (readProc(pid, pi)) {
        say("Parent: /proc says the child's state is '" + string(1, pi.state) + "' = " + stateName(pi.state) + "\n");
        say(runCommand("ps -o pid,ppid,stat,comm -p " + to_string(pid)));
    }
    say("Parent: now calling waitpid() to collect the exit status...\n");
    int st = 0;
    waitFor(pid, &st);
    say("Parent: reaped child. It " + describeStatus(st) + ".\n");
    if (!readProc(pid, pi)) say("Parent: the zombie entry is gone from the process table. Problem solved.\n");
}

static void explainTermination() {
    cout << "\nNormal termination, orphans and zombies - the difference\n"
            "  NORMAL TERMINATION  The process calls exit(code) or returns from main(). The kernel\n"
            "     frees its memory and open files. The parent collects the exit code with\n"
            "     wait()/waitpid(), after which the process disappears completely.\n"
            "  ZOMBIE  The child has FINISHED, but its PARENT IS STILL ALIVE and has not called\n"
            "     wait(). Only a small process-table entry (PID + exit status) remains, shown\n"
            "     with state 'Z' / <defunct>. It uses no CPU or memory, but it holds a PID.\n"
            "     Fix: parent calls wait()/waitpid(), or the parent exits (init then reaps it).\n"
            "  ORPHAN  The child is STILL RUNNING but its PARENT HAS DIED. The kernel re-parents\n"
            "     it to init/systemd (PID 1 or a subreaper), so getppid() changes. When the orphan\n"
            "     ends, init calls wait() and cleans it up.\n"
            "  In short: zombie = dead child, living parent.  orphan = living child, dead parent.\n";
    logOp("Module 6: displayed explanation");
}

static void moduleTermination() {
    while (true) {
        banner("PROCESS TERMINATION AND SYNCHRONIZATION");
        cout << "1. Normal termination: exit(0), exit(1), wait(), waitpid(), exit status\n"
                "2. Parent waits for child (synchronization + exit status)\n"
                "3. Orphan process demonstration\n"
                "4. Zombie process demonstration\n"
                "5. Explain: normal vs orphan vs zombie\n"
                "6. Back to Main Menu" << endl;
        int c = readChoice("Enter choice: ", 1, 6);
        if (c < 0) continue;
        if (c == 6) return;
        switch (c) {
            case 1: demoNormalTermination(); break;
            case 2: demoSynchronization(); break;
            case 3: demoOrphan(); break;
            case 4: demoZombie(); break;
            case 5: explainTermination(); break;
        }
        pauseEnter();
    }
}

// ============================================================================
//  MODULE 7 - FILE PERMISSIONS MANAGEMENT
// ============================================================================
static void explainPermissions() {
    cout << "\nUnderstanding Linux permissions\n"
            "  Three classes: owner (u), group (g), others (o). Each has three bits:\n"
            "     r = read    (4)   file: view contents          directory: list names\n"
            "     w = write   (2)   file: modify contents        directory: create/delete entries\n"
            "     x = execute (1)   file: run as a program       directory: enter it (cd) / access items\n"
            "  Add the numbers per class to get one octal digit, e.g. rwx = 4+2+1 = 7, r-x = 5, rw- = 6.\n"
            "  Common modes:\n"
            "     755 = rwxr-xr-x  owner full; group & others read/execute  (programs, public folders)\n"
            "     644 = rw-r--r--  owner read/write; others read only      (normal documents)\n"
            "     700 = rwx------  owner only; nobody else can touch it    (private files/folders)\n";
    logOp("Module 7: displayed permission explanation");
}

static void viewPermissions() {
    string f;
    if (!askPath("Enter file name: ", true, f)) return;
    struct stat st;
    if (stat(f.c_str(), &st) < 0) { cout << "Error: " << strerror(errno) << endl; return; }
    cout << "Current Permissions: " << octalPerm(st.st_mode) << "  (" << typeChar(st.st_mode) << permString(st.st_mode) << ")" << endl;
    cout << "Owner: " << userName(st.st_uid) << ", Group: " << groupName(st.st_gid) << endl;
    logOp("Module 7: viewed permissions of '" + f + "' = " + octalPerm(st.st_mode));
}

// Shared by the manual and preset options.
static void applyChmod(const string &f, const string &oct) {
    struct stat st;
    if (stat(f.c_str(), &st) < 0) { cout << "Error: " << strerror(errno) << endl; return; }
    cout << "Current Permissions: " << octalPerm(st.st_mode) << endl;
    mode_t newMode = static_cast<mode_t>(strtol(oct.c_str(), nullptr, 8));
    if (chmod(f.c_str(), newMode) < 0) {
        cout << "Error: permission change failed - " << strerror(errno) << endl;
        if (errno == EPERM) cout << "       (only the file's owner or root may change its permissions)" << endl;
        logOp("Module 7: chmod " + oct + " on '" + f + "' failed: " + strerror(errno));
        return;
    }
    cout << "Permissions updated successfully!" << endl;
    if (stat(f.c_str(), &st) == 0)
        cout << "New Permissions: " << octalPerm(st.st_mode) << "  (" << typeChar(st.st_mode) << permString(st.st_mode) << ")" << endl;
    logOp("Module 7: chmod " + oct + " on '" + f + "' succeeded");
}

static bool validOctal(const string &s) {
    if (s.size() < 3 || s.size() > 4) return false;
    for (char c : s)
        if (c < '0' || c > '7') return false;
    return true;
}

static void changePermissions() {
    string f;
    if (!askPath("Enter file name: ", true, f)) return;
    struct stat st;
    if (stat(f.c_str(), &st) == 0) cout << "Current Permissions: " << octalPerm(st.st_mode) << endl;
    string oct = ask("Enter new permissions (octal, e.g. 644): ");
    if (!validOctal(oct)) {
        cout << "Error: '" << oct << "' is not valid. Use 3 or 4 octal digits (each 0-7), e.g. 755." << endl;
        logOp("Module 7: invalid octal '" + oct + "'");
        return;
    }
    applyChmod(f, oct);
}

static void presetPermissions() {
    string f;
    if (!askPath("Enter file name: ", true, f)) return;
    cout << "1. 755 (rwxr-xr-x)\n2. 644 (rw-r--r--)\n3. 700 (rwx------)" << endl;
    int c = readChoice("Choose preset: ", 1, 3);
    if (c < 0) return;
    static const char *presets[] = {"755", "644", "700"};
    applyChmod(f, presets[c - 1]);
}

static void modulePermissions() {
    while (true) {
        banner("FILE PERMISSIONS");
        cout << "1. View Current Permissions\n2. Change Permissions (enter octal)\n"
                "3. Apply Preset (755 / 644 / 700)\n4. Explain r / w / x\n5. Back to Main Menu" << endl;
        int c = readChoice("Enter choice: ", 1, 5);
        if (c < 0) continue;
        if (c == 5) return;
        switch (c) {
            case 1: viewPermissions(); break;
            case 2: changePermissions(); break;
            case 3: presetPermissions(); break;
            case 4: explainPermissions(); break;
        }
        pauseEnter();
    }
}

// ============================================================================
//  MODULE 8 - ADVANCED FEATURES (all seven challenge options + integration)
// ============================================================================

// ---- Feature 1: System Health Report ---------------------------------------
static void healthReport() {
    banner("SYSTEM HEALTH REPORT");
    struct utsname u;
    uname(&u);
    MemStat m = memoryStats();
    DiskStat d = diskStats(g_root);
    double load[3] = {0, 0, 0};
    getloadavg(load, 3);
    vector<ProcInfo> procs = scanProcesses();
    int zombies = 0;
    for (const ProcInfo &p : procs) if (p.state == 'Z') zombies++;

    ostringstream r;
    r << "SYSTEM HEALTH REPORT - generated " << nowStr() << "\n";
    r << "Host / User : " << u.nodename << " / " << userName(getuid()) << "\n";
    r << "OS          : " << osName() << "\n";
    r << "CPU         : " << cpuModel() << " (" << sysconf(_SC_NPROCESSORS_ONLN) << " cores)\n";
    r << "Load average: " << load[0] << " " << load[1] << " " << load[2] << "\n";
    char line[200];
    snprintf(line, sizeof line, "Memory      : %s used / %s total (%.1f%%)\n",
             humanKB(m.usedKB).c_str(), humanKB(m.totalKB).c_str(), m.pct);
    r << line;
    snprintf(line, sizeof line, "Disk        : %s used / %s total (%.0f%%)\n",
             gbText(d.usedB).c_str(), gbText(d.totalB).c_str(), d.pct);
    r << line;
    r << "Uptime      : " << uptimeText(uptimeSeconds()) << "\n";
    r << "Processes   : " << procs.size() << " total, " << zombies << " zombie(s)\n";
    bool healthy = m.pct < 90 && d.pct < 90 && zombies == 0;
    r << "Overall     : " << (healthy ? "HEALTHY" : "ATTENTION NEEDED") << "\n";
    cout << r.str();

    string fname = "health_report_" + nowStr("%Y%m%d_%H%M%S") + ".txt";
    ofstream out(fname);
    if (out) {
        out << r.str();
        cout << "\nReport saved to '" << fname << "'." << endl;
        logOp("Advanced 1: health report saved to " + fname);
    } else {
        cout << "\nWarning: could not save the report file." << endl;
        logOp("Advanced 1: health report displayed (save failed)");
    }
}

// ---- Feature 2: Automatic Backup (also used by the integration challenge) ---
static bool backupFile(const string &rel, string &destOut, string &err) {
    if (mkdir(BACKUP_DIR, 0755) < 0 && errno != EEXIST) { err = string("cannot create Backup directory: ") + strerror(errno); return false; }
    if (!isDirectory(BACKUP_DIR)) { err = "'Backup' exists but is not a directory"; return false; }
    destOut = string(BACKUP_DIR) + "/" + baseName(rel) + "." + nowStr("%Y%m%d_%H%M%S") + ".bak";
    if (!copyFileRaw(rel, destOut, false, err)) return false;
    struct stat a, b;                                // verify the copy has the same size
    if (stat(rel.c_str(), &a) == 0 && stat(destOut.c_str(), &b) == 0 && a.st_size != b.st_size) {
        err = "backup size does not match the original";
        return false;
    }
    return true;
}

static void automaticBackup() {
    banner("AUTOMATIC BACKUP");
    cout << "Enter the files to back up, one per line. Press Enter on an empty line to finish." << endl;
    int ok = 0, bad = 0;
    while (true) {
        string f;
        f = ask("File to back up: ");
        if (f.empty()) break;
        if (!validPath(f, true)) { bad++; continue; }
        string dest, err;
        if (!backupFile(f, dest, err)) {
            cout << "Backup failed for '" << f << "': " << err << endl;
            logOp("Advanced 2: backup of '" + f + "' failed: " + err);
            bad++;
        } else {
            cout << "Backed up '" << f << "' -> '" << dest << "'" << endl;
            logOp("Advanced 2: backed up '" + f + "' to '" + dest + "'");
            ok++;
        }
    }
    cout << "\nBackup finished: " << ok << " succeeded, " << bad << " failed." << endl;
}

// ---- Feature 3: Process Status Search ---------------------------------------
static void processStatusSearch() {
    banner("PROCESS STATUS SEARCH");
    string name = ask("Enter process name: ");
    if (name.empty() || name.size() > 64) { cout << "Error: name must be 1 to 64 characters." << endl; return; }
    string lower = name;
    transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(tolower(c)); });
    int found = 0;
    for (const ProcInfo &p : scanProcesses()) {
        string pn = p.name;
        transform(pn.begin(), pn.end(), pn.begin(), [](unsigned char c) { return static_cast<char>(tolower(c)); });
        if (pn.find(lower) == string::npos) continue;
        if (!found) cout << "PID      PPID     STATE  DESCRIPTION                          NAME" << endl;
        found++;
        char line[200];
        snprintf(line, sizeof line, "%-8d %-8d %-6c %-36s %s", p.pid, p.ppid, p.state, stateName(p.state).c_str(), p.name.c_str());
        cout << line << endl;
    }
    if (!found) cout << "No process named '" << name << "' was found." << endl;
    logOp("Advanced 3: status search '" + name + "' - " + to_string(found) + " match(es)");
}

// ---- Feature 4: Execution Log viewer ---------------------------------------
static void viewLog() {
    banner("EXECUTION LOG");
    ifstream f(LOG_FILE);
    if (!f) { cout << "The log file is empty or missing." << endl; return; }
    vector<string> lines;
    string l;
    while (getline(f, l)) lines.push_back(l);
    size_t start = lines.size() > 25 ? lines.size() - 25 : 0;
    cout << "Showing the last " << (lines.size() - start) << " of " << lines.size() << " entries (file: " << LOG_FILE << ")\n" << endl;
    for (size_t i = start; i < lines.size(); i++) cout << lines[i] << endl;
}

// ---- Feature 5: Permission Analyzer -----------------------------------------
static void permissionAnalyzer() {
    banner("PERMISSION ANALYZER");
    string f;
    if (!askPath("Enter file or directory name: ", true, f)) return;
    struct stat st;
    if (stat(f.c_str(), &st) < 0) { cout << "Error: " << strerror(errno) << endl; return; }
    mode_t m = st.st_mode;
    auto yn = [&](mode_t bit) { return (m & bit) ? "YES" : "no "; };
    cout << "\n'" << f << "'  mode " << octalPerm(m) << "  " << typeChar(m) << permString(m)
         << "  owner=" << userName(st.st_uid) << " group=" << groupName(st.st_gid) << endl;
    cout << "\n            READ   WRITE  EXECUTE" << endl;
    cout << "Owner       " << yn(S_IRUSR) << "    " << yn(S_IWUSR) << "    " << yn(S_IXUSR) << endl;
    cout << "Group       " << yn(S_IRGRP) << "    " << yn(S_IWGRP) << "    " << yn(S_IXGRP) << endl;
    cout << "Others      " << yn(S_IROTH) << "    " << yn(S_IWOTH) << "    " << yn(S_IXOTH) << endl;
    cout << "\nWhat the CURRENT user (" << userName(getuid()) << ") can actually do: "
         << (access(f.c_str(), R_OK) == 0 ? "read " : "") << (access(f.c_str(), W_OK) == 0 ? "write " : "")
         << (access(f.c_str(), X_OK) == 0 ? "execute" : "") << endl;
    if (m & S_IWOTH) cout << "Warning: everybody can write to this item - consider chmod 755 or 644." << endl;
    logOp("Advanced 5: analyzed permissions of '" + f + "'");
}

// ---- Feature 6: Resource Warning --------------------------------------------
static bool askThreshold(const string &prompt, long &out) {
    string s = ask(prompt);
    if (s.empty()) { out = 80; return true; }
    if (!parsePositive(s, out) || out < 1 || out > 100) {
        cout << "Invalid threshold. Enter a whole number from 1 to 100." << endl;
        return false;
    }
    return true;
}

static void resourceWarning() {
    banner("RESOURCE WARNING");
    long memT, diskT;
    if (!askThreshold("Memory warning threshold in % (Enter = 80): ", memT)) return;
    if (!askThreshold("Disk warning threshold in % (Enter = 80): ", diskT)) return;
    MemStat m = memoryStats();
    DiskStat d = diskStats(g_root);
    char line[160];
    snprintf(line, sizeof line, "Memory usage: %.1f%% (threshold %ld%%)", m.pct, memT);
    cout << line << (m.pct >= memT ? "   *** WARNING: memory usage is above the threshold! ***" : "   OK") << endl;
    snprintf(line, sizeof line, "Disk usage  : %.0f%% (threshold %ld%%)", d.pct, diskT);
    cout << line << (d.pct >= diskT ? "   *** WARNING: disk usage is above the threshold! ***" : "   OK") << endl;
    logOp("Advanced 6: resource check mem=" + to_string(static_cast<int>(m.pct)) + "% disk=" + to_string(static_cast<int>(d.pct)) + "%");
}

// ---- Feature 7: Multiple Child Management -----------------------------------
static void multipleChildren() {
    banner("MULTIPLE CHILD MANAGEMENT");
    string s = ask("How many children (3-6, Enter = 4): ");
    long n = 4;
    if (!s.empty() && (!parsePositive(s, n) || n < 3 || n > 6)) {
        cout << "Invalid number. Please enter 3 to 6." << endl;
        return;
    }
    static const int codes[] = {0, 1, 2, 42, 7, 100};
    vector<pid_t> pids;
    logOp("Advanced 7: creating " + to_string(n) + " children");
    for (long i = 0; i < n; i++) {
        pid_t p = fork();
        if (p < 0) { say(string("fork() failed: ") + strerror(errno) + "\n"); break; }
        if (p == 0) {
            // Later children finish sooner, so the finishing order differs from the creation order.
            usleep(static_cast<useconds_t>((n - i) * 200000));
            say("Child " + to_string(i + 1) + " (PID " + to_string(getpid()) + ") exiting with code " + to_string(codes[i]) + "\n");
            exit(codes[i]);
        }
        pids.push_back(p);
    }
    say("Parent: created " + to_string(pids.size()) + " children. Collecting results with waitpid() in creation order...\n");
    say("\n Child   PID      Exit code   Result\n ------  -------  ----------  --------------------------------\n");
    for (size_t i = 0; i < pids.size(); i++) {
        int st = 0;
        waitFor(pids[i], &st);
        char line[200];
        snprintf(line, sizeof line, " %-6zu  %-7d  %-10d  %s\n", i + 1, pids[i],
                 WIFEXITED(st) ? WEXITSTATUS(st) : -1,
                 (WIFEXITED(st) && WEXITSTATUS(st) == 0) ? "success" : "finished with non-zero code");
        say(line);
        logOp("Advanced 7: child " + to_string(pids[i]) + " " + describeStatus(st));
    }
}

// ---- Integration Challenge: Student File Processing System ------------------
static void integrationChallenge() {
    banner("INTEGRATION CHALLENGE - STUDENT FILE PROCESSING SYSTEM");
    logOp("Integration challenge: started");
    string dir = RECORD_DIR;
    string file = dir + "/student.txt";

    // Step 1: directory
    cout << "\n[Step 1/8] Create directory '" << dir << "'" << endl;
    if (mkdir(dir.c_str(), 0755) == 0) {
        cout << "           Directory created successfully!" << endl;
    } else if (errno == EEXIST && isDirectory(dir)) {
        cout << "           Directory already exists - reusing it." << endl;
    } else {
        cout << "           Error: " << strerror(errno) << ". Challenge stopped." << endl;
        logOp(string("Integration challenge: mkdir failed: ") + strerror(errno));
        return;
    }

    // Step 2: file with the group's data
    cout << "[Step 2/8] Create file '" << file << "'" << endl;
    int fd = open(file.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        cout << "           Error: " << strerror(errno) << ". Challenge stopped." << endl;
        logOp(string("Integration challenge: create file failed: ") + strerror(errno));
        return;
    }
    ostringstream content;
    content << "Student Records - Operating Systems Project\n";
    for (const Member &mem : TEAM) content << "Roll No: " << mem.roll << "  Name: " << mem.name << "\n";
    string text = content.str();
    ssize_t w = write(fd, text.c_str(), text.size());
    (void)w;
    close(fd);
    cout << "           File created and filled with the group's records." << endl;

    // Step 3: permissions 644
    cout << "[Step 3/8] Set permission to 644" << endl;
    if (chmod(file.c_str(), 0644) < 0) {
        cout << "           Error: chmod failed - " << strerror(errno) << ". Challenge stopped." << endl;
        return;
    }
    struct stat st;
    stat(file.c_str(), &st);
    cout << "           Permissions are now " << octalPerm(st.st_mode) << " (" << permString(st.st_mode) << ")" << endl;

    // Steps 4-6: fork, exec, wait
    cout << "[Step 4/8] Create a child process with fork()" << endl;
    pid_t pid = fork();
    if (pid < 0) {
        cout << "           Error: fork() failed: " << strerror(errno) << endl;
        return;
    }
    if (pid == 0) {
        // Step 5 happens inside the child
        say("[Step 5/8] Child (PID " + to_string(getpid()) + "): Before exec() - running 'wc -l -w -c " + file + "'\n");
        execlp("wc", "wc", "-l", "-w", "-c", file.c_str(), (char *)nullptr);
        say(string("           Child: exec() failed: ") + strerror(errno) + "\n");
        exit(127);
    }
    say("           Parent (PID " + to_string(getpid()) + ") created child PID " + to_string(pid) + "\n");
    say("[Step 6/8] Parent waits for the child with waitpid()\n");
    int status = 0;
    waitFor(pid, &status);

    // Step 7: final status
    say("[Step 7/8] Final process status\n");
    say("           Child PID " + to_string(pid) + " " + describeStatus(status) + ".\n");
    ProcInfo pi;
    say(readProc(pid, pi) ? "           Warning: child still in the process table.\n"
                          : "           Child fully reaped - no zombie left behind.\n");
    if (!(WIFEXITED(status) && WEXITSTATUS(status) == 0)) {
        say("           The child did not finish successfully, so the backup step is skipped.\n");
        logOp("Integration challenge: child failed - stopped");
        return;
    }

    // Step 8: backup
    cout << "[Step 8/8] Back up the student file" << endl;
    string dest, err;
    if (!backupFile(file, dest, err)) {
        cout << "           Backup failed: " << err << endl;
        logOp("Integration challenge: backup failed: " + err);
        return;
    }
    cout << "           Backup created: " << dest << endl;
    cout << "\nIntegration Challenge completed successfully!" << endl;
    logOp("Integration challenge: completed, backup at " + dest);
}

static void moduleAdvanced() {
    while (true) {
        banner("ADVANCED FEATURES");
        cout << "1. System Health Report\n2. Automatic Backup\n3. Process Status Search\n"
                "4. View Execution Log\n5. Permission Analyzer\n6. Resource Warning\n"
                "7. Multiple Child Management (waitpid)\n"
                "8. INTEGRATION CHALLENGE (Student File Processing System)\n9. Back to Main Menu" << endl;
        int c = readChoice("Enter choice: ", 1, 9);
        if (c < 0) continue;
        if (c == 9) return;
        switch (c) {
            case 1: healthReport(); break;
            case 2: automaticBackup(); break;
            case 3: processStatusSearch(); break;
            case 4: viewLog(); break;
            case 5: permissionAnalyzer(); break;
            case 6: resourceWarning(); break;
            case 7: multipleChildren(); break;
            case 8: integrationChallenge(); break;
        }
        pauseEnter();
    }
}

// ============================================================================
//  MAIN MENU
// ============================================================================
static void showMainMenu() {
    cout << "\n========================================\n"
            "LINUX SYSTEM ADMINISTRATION TOOLKIT\n"
            "========================================\n"
            "1. System Information\n"
            "2. Process Monitoring\n"
            "3. File and Directory Management\n"
            "4. Process Creation (fork)\n"
            "5. Process Execution (exec)\n"
            "6. Process Termination and Synchronization\n"
            "7. File Permissions Management\n"
            "8. Advanced Features\n"
            "9. Exit" << endl;
}

int main() {
    // Unbuffered stdout: output from the toolkit and from its children always
    // appears in the order it happened, even when stdout is a pipe or a file.
    setvbuf(stdout, nullptr, _IONBF, 0);

    char buf[PATH_MAX];
    if (!realpath(".", buf)) {
        cerr << "Fatal: cannot determine the working directory: " << strerror(errno) << endl;
        return 1;
    }
    g_root = buf;
    logOp("Toolkit started by '" + userName(getuid()) + "' in " + g_root);

    cout << "Group: ";
    for (size_t i = 0; i < sizeof(TEAM) / sizeof(TEAM[0]); i++)
        cout << (i ? " | " : "") << TEAM[i].name << " (" << TEAM[i].roll << ")";
    cout << "\nWorking directory (all file operations stay inside it): " << g_root << endl;

    while (true) {
        showMainMenu();
        int c = readChoice("Enter your choice: ", 1, 9);
        if (c < 0) continue;                         // invalid input: message shown, menu redrawn
        switch (c) {
            case 1: moduleSystemInfo(); pauseEnter(); break;
            case 2: moduleProcessMonitoring(); break;
            case 3: moduleFileManagement(); break;
            case 4: moduleFork(); pauseEnter(); break;
            case 5: moduleExec(); pauseEnter(); break;
            case 6: moduleTermination(); break;
            case 7: modulePermissions(); break;
            case 8: moduleAdvanced(); break;
            case 9:
                cout << "Thank you for using the toolkit. Goodbye!" << endl;
                logOp("Toolkit exited normally");
                return 0;
        }
    }
}
