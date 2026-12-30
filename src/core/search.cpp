// Searching in all files of a folder. The helper on another computer does the same there.
#include <algorithm>
#include <thread>
#include "notebook.h"
#include "programs.h"
#include "project.h"
#include "remote.h"
#include "system.h"
#include "text.h"

static const char kBom[] = "\xEF\xBB\xBF";
void keepLine(SearchHit& h, const std::string& line) {
    h.offset = h.start > 60 ? (int)prevGrapheme(line, h.start - 40) : 0;
    h.text = line.substr(h.offset, 240);
}
void searchText(const std::string& path, const std::string& t, const Finder& f, size_t limit, std::vector<SearchHit>& out) {
    limit += out.size();
    int ln = 0;
    for (size_t b = startsWith(t, kBom) ? 3 : 0; b <= t.size() && out.size() < limit; ln++) {
        size_t e = std::min(t.find('\n', b), t.size());
        std::string line = t.substr(b, e - b);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t s, z, at = 0;
        while (out.size() < limit && f.next(line, at, s, z)) {
            out.push_back({path, ln, (int)s, (int)z, ""});
            keepLine(out.back(), line);
            at = z;
        }
        b = e + 1;
    }
}

std::shared_ptr<SearchJob> searchFiles(const std::string& root, std::vector<std::string> files, std::string q, FindOptions opt,
                                       std::function<void(std::vector<SearchHit>, bool)> batch, int limit, std::map<std::string, std::string> open) {
    if (remote::is(root)) return remote::search(root, files, q, opt, std::move(batch), limit, open);
    auto job = std::make_shared<SearchJob>();
    std::thread([=, files = std::move(files), open = std::move(open)] {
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
                if (auto known = open.find(files[i]); known != open.end()) {
                    size_t before = hits.size();
                    searchText(files[i], known->second, f, limit - total, hits);
                    total += int(hits.size() - before);
                    continue;
                }
                if (auto info = sys::fileInfo(p); !info || !info->regular || info->size > (isNotebook(p) ? 64 : 4) << 20) continue;
                std::string t, error;
                if (!sys::readFile(p, t, error) || t.find('\0') != std::string::npos) continue;
                if (isNotebook(p)) {  // the cells, as the editor shows them
                    std::string cells;
                    for (auto& l : notebookLines(std::move(t))) { cells += Notebook::marker(l) ? "" : l; cells += '\n'; }
                    t = std::move(cells);
                }
                size_t before = hits.size();
                searchText(files[i], t, f, limit - total, hits);
                total += int(hits.size() - before);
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
