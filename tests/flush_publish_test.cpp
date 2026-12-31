#include "tsdb/db.hpp"
#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <numeric>
#include <stdexcept>
#include <string>
#include <unistd.h>

using namespace tsdb;
namespace fs = std::filesystem;

int main() {
    alarm(60);
    Options options;
    options.background_maintenance = false;
    options.write_profiling = true;
    options.segment_target_bytes = 64 * 1024;
    options.time_window_ticks = 100;
    std::vector<Point> points;
    for (int t=0; t<150; ++t)
        for (uint64_t id=1; id<=1000; ++id)
            points.push_back({id, t, double(t*1000+id)/8});

    for (auto stage : {"checkpoint_after_segment_rename", "watermark_before_sync",
                       "watermark_after_sync", "watermark_before_publish",
                       "watermark_after_publish", "watermark_before_dirsync", "watermark_after_dirsync",
                       "checkpoint_after_manifest_sync", "checkpoint_before_manifest_rename"}) {
        const auto path = fs::temp_directory_path() /
            ("tsdb-flush-" + std::to_string(getpid()) + "-" + stage);
        assert(!fs::exists(path));
        auto db = DB::open(path, options);
        assert(db->write_batch(points,{false}) == 1);
        setenv("TSDB_TEST_FAULT", stage, 1);
        setenv("TSDB_TEST_IO_ERROR", "1", 1);
        bool hit = false;
        try {
            db->checkpoint();
        } catch (const std::runtime_error& e) {
            hit = std::string(e.what()).find(stage) != std::string::npos;
        }
        unsetenv("TSDB_TEST_FAULT");
        unsetenv("TSDB_TEST_IO_ERROR");
        assert(hit);
        for (auto& entry : fs::directory_iterator(path)) {
            const auto name = entry.path().filename().string();
            assert(name.find("SEG7-") != 0 && name.find("WATERMARK-") != 0);
            assert(entry.path().extension() != ".tmp");
        }
        // Exercise the inline fallback for all three kinds of publication work.
        const bool force_inline = std::string(stage) == "watermark_before_publish";
        if (force_inline) setenv("TSDB_TEST_INLINE_CHECKPOINT_IO", "1", 1);
        db->checkpoint();
        if (force_inline) unsetenv("TSDB_TEST_INLINE_CHECKPOINT_IO");
        auto metrics = db->metrics();
        const auto files = metrics.segment_files;
        assert(files > 2);
        const auto& maintenance = metrics.maintenance_profile;
        assert(maintenance.checkpoints.size() == 1);
        const auto& event = maintenance.checkpoints.front();
        assert(event.writes[SegmentHeader].calls == files * 2);
        assert(event.writes[SegmentBlockIndex].calls >= files);
        assert(event.writes[SegmentSeriesIndex].calls >= files);
        for (const auto& w : event.writes)
            assert(std::accumulate(w.size_histogram.begin(), w.size_histogram.end(), uint64_t{0}) == w.calls);
        assert(std::accumulate(event.exclusive_ns.begin(), event.exclusive_ns.end(), uint64_t{0})
               <= event.elapsed_us * 1000 + 1000);
        db.reset();
        db = DB::open(path, options);
        assert(db->recovery_stats().checkpoint_version == 1);
        assert(db->recovery_stats().replayed_transactions == 0);
        std::vector<uint64_t> ids(1000);
        std::iota(ids.begin(), ids.end(), 1);
        auto scan = db->scan(ids, 0, 150);
        std::vector<int64_t> next(1001);
        Point p{};
        size_t count=0;
        while (scan->next(p)) {
            assert(p.series_id > 0 && p.series_id <= 1000);
            assert(p.timestamp == next[p.series_id]++ && p.timestamp < 150);
            assert(p.value == double(p.timestamp*1000+p.series_id)/8);
            ++count;
        }
        assert(count == points.size());
        scan.reset();
        db.reset();
        std::cout << stage << " recovered " << count << " points across " << files << " files" << std::endl;
        fs::remove_all(path);
    }
}
