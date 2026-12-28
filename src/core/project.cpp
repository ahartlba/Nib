#include "project.h"
#include <algorithm>
#include <mutex>
#include <thread>
#include <unordered_map>
#include "config.h"
#include "programs.h"
#include "system.h"
#include "text.h"

bool isDir(const std::string& p) { auto f = sys::fileInfo(p); return f && f->folder; }
bool fileExists(const std::string& p) { return sys::fileInfo(p).has_value(); }
std::string nameOf(const std::string& p) { return p.substr(p.rfind('/') + 1); }
bool dirExists(const std::string& p) { return isDir(p); }
std::string dirName(const std::string& p) {
    size_t s = p.rfind('/');
    if (s == std::string::npos) return ".";
    return s && p[s - 1] != ':' ? p.substr(0, s) : p.substr(0, s + 1);  // the top is "/" or "C:/"
}
std::string absolutePath(const std::string& p) {
    if (auto r = sys::realPath(p); !r.empty()) return r;
    if (auto r = sys::realPath(dirName(p)); !r.empty()) return r + (r.back() == '/' ? "" : "/") + p.substr(p.rfind('/') + 1);
    return p;
}
bool excluded(const std::string& name, const std::vector<std::string>& patterns) {
    for (auto& p : patterns) if (sys::matches(p, name)) return true;
    return false;
}
std::vector<FileEntry> listDir(const std::string& path) {
    std::vector<FileEntry> v;
    for (auto& e : sys::entries(path)) {
        if (e.name == ".git" || e.name == ".DS_Store" || (sys::kWindows && lower(e.name) == "desktop.ini")) continue;
        v.push_back({e.name, e.kind == sys::Entry::Folder || (e.kind == sys::Entry::Link && isDir(path + "/" + e.name))});
    }
    std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.dir != b.dir ? a.dir : lower(a.name) < lower(b.name); });
    return v;
}
static void walk(const std::string& root, const std::string& rel, const std::vector<std::string>& ex, std::vector<std::string>& out, int depth) {
    if (depth > 24 || out.size() > 200000) return;
    std::vector<std::string> dirs;
    for (auto& e : sys::entries(root + "/" + rel)) {
        if (excluded(e.name, ex)) continue;
        std::string r = rel.empty() ? e.name : rel + "/" + e.name;
        if (e.kind == sys::Entry::Folder) dirs.push_back(r);  // links to folders are skipped, which also avoids cycles
        else if (e.kind == sys::Entry::File) out.push_back(r);
    }
    for (auto& r : dirs) walk(root, r, ex, out, depth + 1);
}
void indexFiles(const std::string& root, std::vector<std::string> ex, std::function<void(std::vector<std::string>)> done) {
    auto finish = [done](std::vector<std::string> f) { std::sort(f.begin(), f.end()); done(std::move(f)); };
    auto plain = [=] {
        std::thread([=] {
            std::vector<std::string> f;
            walk(root, "", ex, f, 0);
            postMain([f = std::move(f), finish]() mutable { finish(std::move(f)); });
        }).detach();
    };
    runAsync({"git", "-c", "core.fsmonitor=false", "ls-files", "-z", "-c", "-o", "--exclude-standard"}, root, "", [=](int st, std::string out) {
        if (st) return plain();
        std::vector<std::string> f;
        for (auto& p : split(out, '\0')) {
            if (p.empty()) continue;
            bool skip = false;
            for (auto& part : split(p, '/')) skip |= excluded(part, ex);
            if (!skip && !isDir(root + "/" + p)) f.push_back(p);
        }
        f.erase(std::unique(f.begin(), f.end()), f.end());
        finish(std::move(f));
    });
}

std::shared_ptr<SearchJob> searchFiles(const std::string& root, std::vector<std::string> files, std::string q, FindOptions opt,
                                       std::function<void(std::vector<SearchHit>, bool)> batch, int limit) {
    auto job = std::make_shared<SearchJob>();
    std::thread([=, files = std::move(files)] {
        std::atomic<size_t> next{0};
        std::atomic<int> total{0};
        auto work = [&] {
            Finder f(q, opt);  // regex state is per thread
            std::vector<SearchHit> hits;
            auto flush = [&] {
                if (hits.empty()) return;
                postMain([job, batch, h = std::move(hits)]() mutable { if (!job->cancel) batch(std::move(h), false); });
                hits.clear();
            };
            for (size_t i; (i = next++) < files.size() && !job->cancel && total < limit;) {
                std::string p = root + "/" + files[i];
                if (auto info = sys::fileInfo(p); !info || !info->regular || info->size > (isNotebook(p) ? 64 : 4) << 20) continue;
                std::string t = readTextFile(p);
                if (t.find('\0') != std::string::npos) continue;
                if (isNotebook(p)) {  // the cells, as the editor shows them
                    std::string cells;
                    for (auto& l : notebookLines(std::move(t))) { cells += Notebook::marker(l) ? "" : l; cells += '\n'; }
                    t = std::move(cells);
                }
                int ln = 0;
                size_t before = hits.size();
                for (size_t b = 0; b <= t.size() && total < limit; ln++) {
                    size_t e = std::min(t.find('\n', b), t.size());
                    std::string line = t.substr(b, e - b);
                    if (!line.empty() && line.back() == '\r') line.pop_back();
                    size_t s, z, at = 0;
                    while (f.next(line, at, s, z)) {
                        // Keep long lines short around the match.
                        size_t from = s > 60 ? prevGrapheme(line, s - 40) : 0;
                        hits.push_back({files[i], ln, (int)s, (int)z, line.substr(from, 240)});
                        at = z;
                        if (++total >= limit) break;
                    }
                    b = e + 1;
                }
                if (hits.size() > before && hits.size() > 50) flush();
            }
            flush();
        };
        std::vector<std::thread> pool;
        for (unsigned i = 0; i < std::clamp(std::thread::hardware_concurrency(), 2u, 8u); i++) pool.emplace_back(work);
        for (auto& t : pool) t.join();
        postMain([job, batch] { if (!job->cancel) batch({}, true); });
    }).detach();
    return job;
}

std::vector<char> diffMarks(const std::vector<std::string>& a, const Document& doc, std::vector<int>* from) {
    int n = (int)a.size(), m = doc.lineCount();
    std::vector<char> marks(m, Document::None);
    int s = 0;
    while (s < n && s < m && a[s] == doc.line(s)) s++;
    while (n > s && m > s && a[n - 1] == doc.line(m - 1)) n--, m--;
    int N = n - s, M = m - s;
    if (from) {
        from->assign(doc.lineCount(), -1);
        for (int i = 0; i < s; i++) (*from)[i] = i;
        for (int i = m; i < doc.lineCount(); i++) (*from)[i] = n + i - m;
    }
    std::vector<char> del(N, 1), add(M, 1);
    // Myers diff on hashed lines, with a cap so huge rewrites stay fast.
    std::hash<std::string> h;
    std::vector<size_t> x(N), y(M);
    for (int i = 0; i < N; i++) x[i] = h(a[s + i]);
    for (int i = 0; i < M; i++) y[i] = h(doc.line(s + i));
    int cap = std::min(N + M, 1500), off = cap + 1;
    std::vector<int> v(2 * cap + 3, 0);
    std::vector<std::vector<int>> trace;
    bool found = N == 0 || M == 0;
    if (!found)
        for (int d = 0; d <= cap && !found; d++) {
            trace.push_back(std::vector<int>(v.begin() + off - d - 1, v.begin() + off + d + 2));
            for (int k = -d; k <= d; k += 2) {
                int i = k == -d || (k != d && v[off + k - 1] < v[off + k + 1]) ? v[off + k + 1] : v[off + k - 1] + 1;
                int j = i - k;
                while (i < N && j < M && i >= 0 && j >= 0 && x[i] == y[j]) i++, j++;
                v[off + k] = i;
                if (i >= N && j >= M) { found = true; break; }
            }
        }
    if (found && N && M) {
        int i = N, j = M;
        for (int d = (int)trace.size() - 1; d >= 0 && (i > 0 || j > 0); d--) {
            auto at = [&](int k) { return trace[d][k + d + 1]; };
            int k = i - j;
            int pk = k == -d || (k != d && at(k - 1) < at(k + 1)) ? k + 1 : k - 1;
            int pi = at(pk), pj = pi - pk;
            if (!d) { pi = pj = 0; }
            while (i > pi && j > pj && i > 0 && j > 0) { i--; j--; del[i] = 0; add[j] = 0; }
            i = std::max(pi, 0); j = std::max(pj, 0);
        }
    }
    // Neighbouring deletions and additions count as modifications.
    int i = 0, j = 0;
    while (i < N || j < M) {
        int di = i, dj = j;
        while (i < N && del[i]) i++;
        while (j < M && add[j]) j++;
        int dn = i - di, an = j - dj;
        for (int k = 0; k < an; k++) marks[s + dj + k] = dn ? Document::Modified : Document::Added;
        if (dn && !an && !marks.empty()) { char& c = marks[std::min(s + j, (int)marks.size() - 1)]; if (c == Document::None) c = Document::DeletedAbove; }
        if (!dn && !an) { if (from && j < M) (*from)[s + j] = s + i; i++, j++; }
    }
    return marks;
}
