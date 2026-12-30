#include "project.h"
#include <algorithm>
#include <atomic>
#include <mutex>
#include <thread>
#include <unordered_map>
#include "config.h"
#include "programs.h"
#include "remote.h"
#include "system.h"
#include "text.h"

static const char kBom[] = "\xEF\xBB\xBF";
std::vector<HitEdit> replaceHits(const std::string& line, const SearchHit* h, const SearchHit* last, const Finder& f, const std::string& with, bool regex) {
    std::vector<HitEdit> out;
    std::vector<std::pair<int, int>> groups;
    size_t s, z, at = 0;
    // From the start of the line on, as the search went
    while (h != last && f.next(line, at, s, z, &groups)) {
        while (h != last && h->start < (int)s) h++;
        if (h != last && h->start == (int)s) {
            if (h->end == (int)z && (int)line.size() >= h->offset && !line.compare(h->offset, 240, h->text)) out.push_back({(int)s, (int)z, regex ? f.expand(with, line, groups) : with});
            h++;
        }
        at = z;
    }
    return out;
}
void replaceInFiles(const std::string& root, std::map<std::string, std::vector<SearchHit>> all, std::string query, FindOptions opt, std::string with, std::function<void(std::vector<FileReplaced>)> done) {
    std::thread([=, all = std::move(all)] {
        std::vector<FileReplaced> result(all.size());
        std::vector<const std::pair<const std::string, std::vector<SearchHit>>*> order;
        for (auto& x : all) order.push_back(&x);
        std::atomic<size_t> next{0};
        auto work = [&] { Finder f(query, opt); for (size_t at; (at = next++) < order.size();) {
            auto& [path, hits] = *order[at];
            FileReplaced& r = result[at];
            r.path = path;
            if (sys::readFile(root + "/" + path, r.before, r.error)) {
                const std::string& t = r.before;
                size_t copied = 0, b = startsWith(t, kBom) ? 3 : 0;
                int ln = 0;
                for (size_t i = 0; i < hits.size() && b <= t.size(); ln++) {
                    size_t e = std::min(t.find('\n', b), t.size()), k = i;
                    while (k < hits.size() && hits[k].line == ln) k++;
                    if (k > i) {
                        std::string line = t.substr(b, e - b);
                        if (!line.empty() && line.back() == '\r') line.pop_back();
                        for (auto& x : replaceHits(line, &hits[i], hits.data() + k, f, with, opt.regex)) {
                            r.after.append(t, copied, b + x.start - copied);
                            r.after += x.text;
                            copied = b + x.end;
                            r.count++;
                            r.edits.push_back({{{ln, x.start}, {ln, x.end}}, std::move(x.text)});
                        }
                        i = k;
                    }
                    b = e + 1;
                }
                r.after.append(t, copied);
                r.skipped = (int)hits.size() - r.count;
                if (r.count && r.after != r.before && !sys::saveFile(root + "/" + path, r.after, r.error)) r.count = 0;
            }
            if (!r.count) { r.before.clear(); r.after.clear(); r.edits.clear(); }
        } };
        std::vector<std::thread> more;  // to another computer the way there and back counts, not the work
        if (remote::is(root)) for (size_t i = 1; i < std::min<size_t>(order.size(), 6); i++) more.emplace_back(work);
        work();
        for (auto& t : more) t.join();
        postMain([done, result = std::move(result)]() mutable { done(std::move(result)); });
    }).detach();
}

std::vector<char> diffMarks(const std::vector<std::string>& a, const std::vector<std::string>& doc, std::vector<int>* from) {
    int n = (int)a.size(), m = (int)doc.size();
    std::vector<char> marks(m, LineMark::None);
    int s = 0;
    while (s < n && s < m && a[s] == doc[s]) s++;
    while (n > s && m > s && a[n - 1] == doc[m - 1]) n--, m--;
    int N = n - s, M = m - s;
    if (from) {
        from->assign((int)doc.size(), -1);
        for (int i = 0; i < s; i++) (*from)[i] = i;
        for (int i = m; i < (int)doc.size(); i++) (*from)[i] = n + i - m;
    }
    std::vector<char> del(N, 1), add(M, 1);
    // Myers diff on hashed lines, with a cap so huge rewrites stay fast.
    std::hash<std::string> h;
    std::vector<size_t> x(N), y(M);
    for (int i = 0; i < N; i++) x[i] = h(a[s + i]);
    for (int i = 0; i < M; i++) y[i] = h(doc[s + i]);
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
        for (int k = 0; k < an; k++) marks[s + dj + k] = dn ? LineMark::Modified : LineMark::Added;
        if (dn && !an && !marks.empty()) { char& c = marks[std::min(s + j, (int)marks.size() - 1)]; if (c == LineMark::None) c = LineMark::DeletedAbove; }
        if (!dn && !an) { if (from && j < M) (*from)[s + j] = s + i; i++, j++; }
    }
    return marks;
}
bool isPicture(const std::string& path) {
    static const std::set<std::string> known = {"png", "apng", "jpg", "jpeg", "jpe", "jfif", "gif", "webp", "bmp", "tif", "tiff", "heic", "heif", "avif", "ico", "icns", "tga", "psd", "jp2", "exr", "hdr"};
    size_t dot = path.rfind('.'), slash = path.rfind('/');
    return dot != std::string::npos && (slash == std::string::npos || dot > slash) && known.count(lower(path.substr(dot + 1))) > 0;
}
