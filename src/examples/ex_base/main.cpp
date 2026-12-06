//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Base library: logging, byte streams, string and path helpers, JSON, CBOR, SHA-256, processes, the thread pool, the circular buffer and timing.
 *
 * Every step checks its result and the example exits non-zero on a mismatch.
 * All files are written to a temporary directory.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <numeric>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

bool expect(bool condition, std::string_view what)
{
    std::println("{} {}", condition ? "  ok  " : "  FAIL", what);
    return condition;
}

//=============================================================================================================
/** One task of the thread pool: the thread that ran it and when, in ms since the batch started. */
struct TaskRecord
{
    std::thread::id thread;
    double start = 0.0;
    double stop = 0.0;
    double rms = 0.0;
};

//=============================================================================================================
/** A timeline of @p tasks with one lane per thread, the calling thread first. */
viz::DisplayList task_timeline(const std::vector<TaskRecord>& tasks, std::thread::id caller, const viz::TextMetrics& metrics, const viz::Font& font)
{
    std::vector<std::thread::id> lanes{caller};
    for (const TaskRecord& task : tasks) {
        if (std::find(lanes.begin(), lanes.end(), task.thread) == lanes.end()) {
            lanes.push_back(task.thread);
        }
    }
    double end = 0.0;
    for (const TaskRecord& task : tasks) {
        end = std::max(end, task.stop);
    }
    const double line = metrics.height(font);
    const double width = 1000.0;
    const double left = 110.0;
    const double top = 2.0 * line + 14.0;
    const double laneHeight = 30.0;
    const double plotWidth = width - left - 20.0;
    const double plotHeight = std::max(300.0, laneHeight * static_cast<double>(lanes.size()));
    const double rowHeight = plotHeight / static_cast<double>(lanes.size());
    const double height = top + plotHeight + 2.0 * line + 24.0;
    const auto xOf = [&](double ms) {
        return left + ms / end * plotWidth;
    };
    viz::Canvas canvas(width, height, viz::Color::white());
    canvas.set_antialiasing(true);
    viz::Font titleFont = font;
    titleFont.pixel_size *= 1.25;
    titleFont.bold = true;
    canvas.set_font(titleFont);
    canvas.set_pen(viz::Color{51, 51, 51});
    canvas.draw_text(viz::Rect{0, 4, width, 1.5 * line}, viz::Align::Center,
                     std::format("ThreadPool::parallel_map: {} channels on {} threads", tasks.size(), lanes.size()));
    canvas.set_font(font);
    for (const double t : viz::nice_ticks(0.0, end, 10)) {
        canvas.set_pen(viz::Pen{{230, 230, 230}, 1});
        canvas.draw_line({xOf(t), top}, {xOf(t), top + plotHeight});
        canvas.set_pen(viz::Color{51, 51, 51});
        canvas.draw_text(viz::Rect{xOf(t) - 40, top + plotHeight + 4, 80, line}, viz::Align::HCenter | viz::Align::Top, viz::tick_label(t));
    }
    canvas.draw_text(viz::Rect{left, height - line - 6, plotWidth, line}, viz::Align::Center, "time since the call (ms)");
    static constexpr std::array<viz::Color, 4> kColors = {viz::Color{70, 130, 180}, viz::Color{221, 132, 82}, viz::Color{85, 168, 104},
                                                          viz::Color{129, 114, 179}};
    for (std::size_t lane = 0; lane < lanes.size(); ++lane) {
        const double y = top + static_cast<double>(lane) * rowHeight;
        canvas.set_pen(viz::Color{51, 51, 51});
        canvas.draw_text(viz::Rect{0, y, left - 10, rowHeight}, viz::Align::Right | viz::Align::VCenter,
                         lane == 0 ? std::string("calling thread") : std::format("worker {}", lane));
        for (std::size_t i = 0; i < tasks.size(); ++i) {
            if (tasks[i].thread != lanes[lane]) {
                continue;
            }
            const viz::Rect bar{xOf(tasks[i].start), y + 0.15 * rowHeight, std::max(1.0, xOf(tasks[i].stop) - xOf(tasks[i].start) - 1.0), 0.7 * rowHeight};
            canvas.fill_rect(bar, viz::Brush::solid(kColors[i % kColors.size()]));
            if (bar.width > metrics.advance(font, std::to_string(i)) + 4.0) {
                canvas.set_pen(viz::Color::white());
                canvas.draw_text(bar, viz::Align::Center, std::to_string(i));
            }
        }
    }
    canvas.set_pen(viz::Pen{{136, 136, 136}, 1});
    canvas.draw_rect(viz::Rect{left, top, plotWidth, plotHeight});
    return canvas.take();
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "mne_cpp_ex_base";
    std::filesystem::create_directories(dir);
    bool ok = true;

    //! [log_file_usage]
    Log::set_file(dir / "example.log"); // printed to the console, and a plain-text copy here
    Log::info("logging to {}", utf8_from_path(Log::file()));
    //! [log_file_usage]
    Log::set_file({});
    std::string logText;
    {
        std::ifstream logFile(dir / "example.log"); // closed before the directory is removed, which Windows refuses while it is open
        logText.assign(std::istreambuf_iterator<char>(logFile), {});
    }
    ok &= expect(logText.find("logging to") != std::string::npos, "Log wrote the message to the log file");

    //! [log_usage]
    Log::warning("channel {} is flat", "MEG 0113"); // formatted as by std::format
    //! [log_usage]

    //! [log_capture_usage]
    LogCapture capture; // in a test: record instead of printing
    Log::warning("channel MEG 0113 is flat");
    const int flat = capture.count(Log::Level::Warning, "flat");
    //! [log_capture_usage]
    ok &= expect(flat == 1 && capture.entries().size() == 1, "LogCapture recorded the warning");

    //! [byte_stream_usage]
    const std::vector<float> samples = {1.5f, -0.25f};
    {
        auto out = FileByteStream::open(dir / "data.bin", FileByteStream::Mode::Write);
        out->write_big_endian(std::int32_t(samples.size())); // FIFF byte order
        out->write_big_endian(samples.data(), samples.size());
    }
    auto in = FileByteStream::open(dir / "data.bin", FileByteStream::Mode::Read);
    std::int32_t count = 0;
    in->read_big_endian(count);
    std::vector<float> back(static_cast<std::size_t>(count));
    in->read_big_endian(back.data(), back.size());
    //! [byte_stream_usage]
    ok &= expect(back == samples && in->at_end(), "FileByteStream read back the big-endian samples");
    in.reset(); // Windows does not remove an open file

    //! [memory_byte_stream_usage]
    MemoryByteStream memory;
    memory.write_big_endian(std::int16_t{0x0102});
    const bool bigEndian = memory.data()[0] == std::byte{0x01}; // most significant byte first
    //! [memory_byte_stream_usage]
    ok &= expect(bigEndian && memory.size() == 2, "MemoryByteStream stores values most significant byte first");

    //! [thread_pool_usage]
    const std::vector<int> channels = {0, 1, 2, 3};
    const std::vector<double> power = ThreadPool::global().parallel_map(channels, [](int ch) { return 0.5 * ch; }); // in order
    auto background = ThreadPool::global().submit([] { return 42; });
    // A sum over fixed partitions, combined in partition order: the same bits on any number of threads
    const std::vector<double> trace(10000, 0.25);
    std::vector<double> partial(8);
    ThreadPool::global().parallel_for_partitions(0, trace.size(), partial.size(), [&](std::size_t p, std::size_t first, std::size_t last) {
        partial[p] = std::accumulate(trace.begin() + static_cast<std::ptrdiff_t>(first), trace.begin() + static_cast<std::ptrdiff_t>(last), 0.0);
    });
    const double total = std::accumulate(partial.begin(), partial.end(), 0.0);
    //! [thread_pool_usage]
    ok &= expect(power == std::vector<double>({0.0, 0.5, 1.0, 1.5}) && background.get() == 42, "ThreadPool mapped the channels in order");
    ok &= expect(total == 2500.0, "ThreadPool summed 10000 samples over 8 fixed partitions");

    //! [thread_pool_figure]
    // A heavier batch: the RMS of 48 channels of 200 000 samples each, and which thread computed which channel when
    std::vector<int> manyChannels(48);
    std::iota(manyChannels.begin(), manyChannels.end(), 0);
    const auto batchStart = std::chrono::steady_clock::now();
    const std::vector<TaskRecord> tasks = ThreadPool::global().parallel_map(manyChannels, [batchStart](int ch) {
        const auto ms = [batchStart] {
            return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - batchStart).count();
        };
        TaskRecord task{std::this_thread::get_id(), ms(), 0.0, 0.0};
        double sum = 0.0;
        for (int i = 0; i < 200000; ++i) {
            const double v = std::sin(0.001 * (ch + 1) * i);
            sum += v * v;
        }
        task.rms = std::sqrt(sum / 200000.0);
        task.stop = ms();
        return task;
    });
    const bool rmsOk = std::all_of(tasks.begin(), tasks.end(), [](const TaskRecord& task) { return std::fabs(task.rms - std::sqrt(0.5)) < 0.02; });
    ok &= expect(tasks.size() == 48 && rmsOk, "ThreadPool computed the RMS of 48 sine channels, each about 1/sqrt(2)");
    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    viz::FigureWriter::save(task_timeline(tasks, std::this_thread::get_id(), metrics, viz::Font{"", 0.0, 13.0}), "thread_pool",
                            std::format("Each bar is one channel of ThreadPool::global().parallel_map, placed on the thread that "
                                        "computed it ({} workers and the calling thread, which works through the range too).",
                                        ThreadPool::global().thread_count()));
    //! [thread_pool_figure]

    //! [string_utils_usage]
    const StringList fields = split(trimmed(" MEG 0113, 1.5e-13 \n"), ','); // a line of a text file
    const std::optional<double> scale = to_double(fields[1]);               // locale independent
    const bool isGz = iequals(utf8_from_path(path_from_utf8("T1.NII.GZ").extension()), ".gz");
    //! [string_utils_usage]
    ok &= expect(fields[0] == "MEG 0113" && scale == 1.5e-13 && isGz, "string helpers parsed the line");

    //! [command_line_usage]
    // Qt:   QCommandLineParser parser; parser.addOption({{"r", "repeats"}, "Runs.", "n", "3"}); parser.process(app);
    CommandLineParser parser("Averages the epochs of a raw file.");
    parser.add_help_option();
    parser.add_option({{"r", "repeats"}, "Runs per measurement.", "n", "3"});
    parser.add_option({{"proj"}, "Apply the SSP projectors.", {}, {}});
    parser.add_positional_argument("raw", "Raw data file.");
    const std::vector<std::string> args{"mne_average", "--proj", "-r", "5", "sample_raw.fif"};
    const bool parsed = parser.parse(args); // in main(): parser.process(argc, argv, "mne_average", version);
    const std::optional<int> repeats = to_int(parser.value("repeats"));
    //! [command_line_usage]
    ok &= expect(parsed && parser.is_set("proj") && repeats == 5 && parser.positional_arguments() == std::vector<std::string>{"sample_raw.fif"},
                 "CommandLineParser read the options and the file");

    //! [json_usage]
    // Qt:   QJsonParseError error;
    //       QJsonObject cfg = QJsonDocument::fromJson(bytes, &error).object();
    //       int rate = cfg.value("sfreq").toInt(1000);
    //       cfg["channels"] = QJsonArray{"MEG 0113", "EEG 001"};
    //       QByteArray out = QJsonDocument(cfg).toJson(QJsonDocument::Compact);
    JSONParseError parseError;
    JSONObject cfg = JSONDocument::from_json(R"({"sfreq": 600, "device": "neuromag"})", &parseError).object();
    const int rate = cfg.value("sfreq").to_int(1000);       // safe fallback on a missing key or wrong type
    const bool hasGain = !cfg.value("gain").is_undefined(); // missing keys are undefined; non-const [] inserts, as in Qt
    cfg["channels"] = JSONArray{"MEG 0113", "EEG 001"};
    const std::string out = JSONDocument(cfg).to_json(JSONDocument::Compact); // keys sorted, like Qt
    //! [json_usage]
    ok &= expect(parseError.error == JSONParseError::NoError && rate == 600 && !hasGain && out == R"({"channels":["MEG 0113","EEG 001"],"device":"neuromag","sfreq":600})",
                 "JSONDocument parsed, edited and wrote the configuration");

    //! [xml_usage]
    // Qt:   QXmlStreamReader xml(&file);
    //       while (!xml.atEnd()) if (xml.readNext() == QXmlStreamReader::StartElement && xml.name() == u"sensor") ...
    const Expected<XMLElement> layout = parse_xml(R"(<sensors><sensor id="1"><name>Fp1</name><x>-27.5</x></sensor></sensors>)");
    std::string firstSensor;
    if (layout) {
        for (const XMLElement& sensor : layout->children) // XMLElement::child() finds the first one by local name
            if (sensor.local_name() == "sensor" && sensor.child("name"))
                firstSensor = firstSensor.empty() ? sensor.child("name")->text : firstSensor;
    } else {
        Log::warning("{}", layout.error().what()); // the line where the document is not well formed
    }
    //! [xml_usage]
    ok &= expect(firstSensor == "Fp1" && layout && *layout->children.front().attribute("id") == "1", "parse_xml read the sensor layout");

    //! [cbor_usage]
    // Qt:   QCborMap header;
    //       header["sfreq"] = 600;
    //       header["payload"] = QByteArray(raw, 3);
    //       QByteArray encoded = QCborValue(header).toCbor();
    //       QCborValue decoded = QCborValue::fromCbor(encoded, &error);
    CBORMap header{{"sfreq", 600}, {"device", "neuromag"}};
    header["payload"] = CborByteArray{std::byte{1}, std::byte{2}, std::byte{3}}; // binary stays binary
    const CborByteArray encoded = CBORValue(header).to_cbor();                   // same bytes as QCborValue::toCbor()
    CBORParseError cborError;
    const CBORValue decoded = CBORValue::from_cbor(encoded, &cborError);
    const std::int64_t sfreq = decoded["sfreq"].to_integer();
    const JSONValue asJson = decoded.to_json_value(); // byte strings become base64url text
    //! [cbor_usage]
    ok &= expect(cborError.error == CBORParseError::NoError && sfreq == 600 && decoded["payload"].to_byte_array().size() == 3 && asJson["payload"].to_string() == "AQID",
                 "CBORValue encoded and decoded a header with a byte string");

    //! [json_stream_parser_usage]
    JSONStreamParser stream; // NDJSON from a socket, split anywhere
    std::vector<double> latencies;
    stream.set_document_callback([&](JSONDocument&& event) { latencies.push_back(event["latency"].to_double()); });
    for (const std::string_view packet : {"{\"latency\":1.5}\n{\"lat", "ency\":2", ".25}\n{\"latency\":3}"}) {
        if (!stream.feed(packet)) { // malformed input: report and resynchronize
            Log::warning("bad JSON at byte {}: {}", stream.error().offset, stream.error().error_string());
            stream.reset();
        }
    }
    //! [json_stream_parser_usage]
    ok &= expect(latencies == std::vector<double>({1.5, 2.25, 3.0}), "JSONStreamParser emitted each event as it closed");

    //! [sha256_usage]
    // Qt:   QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha256).toHex()
    const std::string fingerprint = to_hex(SHA256::hash("abc"));
    SHA256 incremental; // or feed a large file block by block
    incremental.update("a").update("bc");
    //! [sha256_usage]
    ok &= expect(fingerprint == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad" && incremental.digest() == SHA256::hash("abc"),
                 "SHA256 hashed a message in one call and incrementally");

    //! [raster_image_usage]
    // Qt:   QImage image(64, 48, QImage::Format_RGB32); QPainter p(&image); p.drawPolygon(...); image.save("frame.png");
    RasterImage frame(64, 48, {0, 0, 0});
    const std::array<PointF, 3> triangle = {{{4.0, 40.0}, {60.0, 40.0}, {32.0, 4.0}}};
    frame.fill_polygon(triangle, {255, 128, 0}); // anti-aliased edges
    frame.draw_text(2, 47, "t = 12.5 ms", {255, 255, 255});
    const std::vector<std::uint8_t> png = frame.encode_png(); // or frame.save_png(path)
    //! [raster_image_usage]
    ok &= expect(frame.pixel(32, 30) == RGB{255, 128, 0} && png.size() > 8 && png[1] == 'P', "RasterImage filled a triangle and encoded a PNG");

    //! [process_usage]
    // Qt:   QProcess p; p.start("python3", {"--version"}); p.waitForFinished(5000); p.readAllStandardOutput();
    ProcessOptions options;
    options.timeout = std::chrono::seconds(5); // killed if it takes longer
    const ProcessResult python = run_process("python3", std::vector<std::string>{"--version"}, options);
    Log::info("{} on {} ({}): {}", host_name(), os_pretty_name(), cpu_architecture(), python.ok() ? python.std_out : python.error);
    Log::info("{} network interface(s) with a hardware address", hardware_addresses().size());
    //! [process_usage]
    ok &= expect(!host_name().empty() && !os_pretty_name().empty() && (python.started || !python.error.empty()),
                 "run_process ran a program and the host was described");

    //! [shared_memory_usage]
    // Qt:   QSharedMemory memory("key"); memory.create(4096); ... QSharedMemory other("key"); other.attach();
    const std::string segmentName = std::format("mnex{}", current_process_id()); // short: macOS allows 31 characters
    auto segment = SharedMemorySegment::create(segmentName, 4096);               // the creator owns the name
    auto mapped = SharedMemorySegment::open(segmentName);                        // e.g. in another process
    if (segment && mapped) {
        segment->bytes()[0] = std::byte{42};
    }
    //! [shared_memory_usage]
    ok &= expect(segment && mapped && mapped->bytes()[0] == std::byte{42} && !mapped->owner(), "SharedMemorySegment shared its bytes under a name");

    //! [circular_buffer_usage]
    CircularBuffer<double> buffer(4); // one thread pushes, another pops
    buffer.push(std::array{1.0, 2.0, 3.0});
    double first = 0.0;
    double second = 0.0;
    buffer.pop(first);
    buffer.pop(second);
    //! [circular_buffer_usage]
    ok &= expect(first == 1.0 && second == 2.0 && buffer.size() == 1, "CircularBuffer pops in FIFO order, one element left");

    //! [cycle_clock_usage]
    // Real-time thread: two readings of the cycle counter, no allocation, no system call
    const std::uint64_t begin = CycleClock::now();
    double work = 0.0;
    for (int i = 1; i <= 1000; ++i) {
        work += std::sqrt(static_cast<double>(i));
    }
    const std::uint64_t end = CycleClock::now();
    // Control side: ticks to time (the first ns_per_tick() calibrates the counter once)
    const std::chrono::nanoseconds spent = CycleClock::to_nanoseconds(end - begin);
    //! [cycle_clock_usage]
    ok &= expect(end >= begin && spent.count() >= 0 && work > 0.0,
                 std::format("CycleClock timed 1000 square roots: {} ns ({} counter)", spent.count(), CycleClock::hardware() ? "hardware" : "steady-clock"));

    //! [duration_histogram_usage]
    DurationHistogram durations; // fixed memory, allocated once
    for (int i = 1; i <= 1000; ++i) {
        durations.record(std::chrono::microseconds(i)); // allocation-free
    }
    const DurationSummary summary = durations.summary();
    Log::info("p50 {} ns, p99 {} ns, p99.9 {} ns of {} durations", summary.p50.count(), summary.p99.count(), summary.p999.count(), summary.count);
    //! [duration_histogram_usage]
    const auto within = [](std::chrono::nanoseconds value, double expected) {
        return std::abs(static_cast<double>(value.count()) - expected) <= expected * DurationHistogram::kRelativeError;
    };
    ok &= expect(summary.count == 1000 && within(summary.p50, 500e3) && within(summary.p99, 990e3) && within(summary.p999, 999e3),
                 "DurationHistogram reports p50, p99 and p99.9 within 1/128");

    std::error_code removeError;
    std::filesystem::remove_all(dir, removeError);
    ok &= expect(!removeError, std::format("the example's files were removed{}", removeError ? ": " + removeError.message() : std::string()));
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
