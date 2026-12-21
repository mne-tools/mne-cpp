//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     mne_test.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The test framework of MNE-CPP: suites, data-driven functions and checks without Qt (TASK 26, D60).
 *
 * A test is a class whose test functions are registered with MNE_TEST_MAIN; the functions initTestCase(),
 * cleanupTestCase(), init() and cleanup() run around them when the class has them, and a function with a data
 * table names the function that fills it (MNE_TEST_DATA). The checks follow Qt Test, so a test ported from it keeps
 * its shape and its output: MNE_VERIFY, MNE_VERIFY2, MNE_COMPARE (with Qt Test's comparison of floating-point
 * values), MNE_SKIP, MNE_FAIL and MNE_FETCH end or read the current function; MNE_CHECK counts a failure and goes
 * on (for helpers that return a value); MNE_TRY_VERIFY and MNE_TRY_COMPARE poll until a timeout and
 * MNE_VERIFY_THROWS_EXCEPTION expects an exception. The output lines are Qt Test's (PASS, FAIL!, SKIP, Totals), which
 * scripts/quality/summarize_test_run.py reads.
 *
 * @code
 * class TestMath
 * {
 * public:
 *     void initTestCase() { m_values = {1.0, 2.0}; }
 *     void sum() { MNE_COMPARE(m_values[0] + m_values[1], 3.0); }
 *     void square_data()
 *     {
 *         mne::test::add_column<double>("x");
 *         mne::test::add_column<double>("expected");
 *         mne::test::new_row("two") << 2.0 << 4.0;
 *     }
 *     void square()
 *     {
 *         MNE_FETCH(double, x);
 *         MNE_FETCH(double, expected);
 *         MNE_COMPARE(x * x, expected);
 *     }
 * private:
 *     std::vector<double> m_values;
 * };
 * MNE_TEST_MAIN(TestMath, MNE_TEST(sum), MNE_TEST_DATA(square))
 * @endcode
 *
 * The executable runs every function, or those named on the command line; -functions lists them, -o <file>,txt
 * writes the output to a file as well. The exit code is the number of failed functions (at most 127). A wait that may
 * take long on a slow runner ends at deadline(), nine tenths of the test's TIMEOUT (time_limit()), not at a fixed time.
 */

#ifndef MNE_TESTS_MNE_TEST_H
#define MNE_TESTS_MNE_TEST_H

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <any>
#include <chrono>
#include <cmath>
#include <concepts>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <typeinfo>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::test
//=============================================================================================================

namespace mne::test
{

namespace detail
{

/** A column of a data table: its name, the type of its values and how a number of another type becomes one. */
struct Column
{
    std::string name;
    const std::type_info* type = nullptr;
    std::function<bool(std::any&)> convert;
};

/** A row of a data table. */
struct Row
{
    std::string tag;
    std::vector<std::any> values;
};

/** The table of a data-driven function. */
struct Table
{
    std::vector<Column> columns;
    std::vector<Row> rows;
};

/** What the running function has done. */
struct State
{
    std::string suite;
    std::string function;
    std::string tag;
    const Row* row = nullptr;
    const Table* table = nullptr;
    Table building;
    bool failed = false;
    bool skipped = false;
    int passed_functions = 0;
    int failed_functions = 0;
    int skipped_functions = 0;
    int check_failures = 0;
    std::ofstream log;
};

inline State& state()
{
    static State current;
    return current;
}

/** Writes a line of output to the console and to the -o file. */
inline void out(const std::string& line)
{
    std::cout << line << '\n'
              << std::flush;
    if (state().log.is_open()) {
        state().log << line << '\n'
                    << std::flush;
    }
}

inline std::string location(const char* file, int line)
{
    return std::string("   Loc: [") + file + "(" + std::to_string(line) + ")]";
}

inline std::string current_name()
{
    const State& s = state();
    std::string name = s.suite + "::" + s.function + "(";
    name += s.tag;
    return name + ")";
}

inline void fail(const std::string& message, const char* file, int line)
{
    State& s = state();
    s.failed = true;
    out("FAIL!  : " + current_name() + " " + message);
    out(location(file, line));
}

template<typename T>
concept Printable = requires(std::ostream & os, const T& value)
{
    os << value;
};

template<typename T>
std::string to_text(const T& value)
{
    if constexpr (std::same_as<T, bool>) {
        return value ? "true" : "false";
    } else if constexpr (std::is_floating_point_v<T>) {
        std::ostringstream os;
        os.precision(std::numeric_limits<T>::max_digits10);
        os << value;
        return os.str();
    } else if constexpr (std::is_convertible_v<const T&, std::string_view>) {
        return "\"" + std::string(std::string_view(value)) + "\"";
    } else if constexpr (std::is_enum_v<T>) {
        return std::to_string(static_cast<std::underlying_type_t<T>>(value));
    } else if constexpr (Printable<T>) {
        std::ostringstream os;
        os << value;
        return os.str();
    } else {
        return "<value of " + std::string(typeid(T).name()) + ">";
    }
}

/** Qt Test's qFuzzyIsNull and qFuzzyCompare for double and float. */
template<std::floating_point T>
bool fuzzy_is_null(T value)
{
    if constexpr (std::same_as<T, float>) {
        return std::abs(value) <= 0.00001f;
    } else {
        return std::abs(value) <= 0.000000000001;
    }
}

template<std::floating_point T>
bool fuzzy_compare(T actual, T expected)
{
    if constexpr (std::same_as<T, float>) {
        return std::abs(actual - expected) * 100000.f <= std::min(std::abs(actual), std::abs(expected));
    } else {
        return std::abs(actual - expected) * 1000000000000. <= std::min(std::abs(actual), std::abs(expected));
    }
}

/** Qt Test's comparison of floating-point values: NaN equals NaN, infinities by sign, near zero absolutely. */
template<std::floating_point T>
bool floating_equal(T actual, T expected)
{
    switch (std::fpclassify(expected)) {
        case FP_INFINITE:
            return (expected < 0) == (actual < 0) && std::fpclassify(actual) == FP_INFINITE;
        case FP_NAN:
            return std::fpclassify(actual) == FP_NAN;
        default:
            if (!fuzzy_is_null(expected)) {
                return fuzzy_compare(actual, expected);
            }
            [[fallthrough]];
        case FP_SUBNORMAL:
        case FP_ZERO:
            return fuzzy_is_null(actual);
    }
}

/** Integers that std::cmp_equal takes: not bool and no character type. */
template<typename T>
concept Integer = std::integral<T> && !std::same_as<T, bool> && !std::same_as<T, char> && !std::same_as<T, wchar_t> &&
    !std::same_as<T, char8_t> && !std::same_as<T, char16_t> && !std::same_as<T, char32_t>;

template<typename A, typename E>
bool equal(const A& actual, const E& expected)
{
    if constexpr (Integer<A> && Integer<E>) {
        // By value, so -1 never equals the largest unsigned value (and no sign-compare warning)
        return std::cmp_equal(actual, expected);
    } else if constexpr (std::same_as<A, bool> && Integer<E>) {
        // A flag against 0 or 1, as Qt Test compared it (MSVC warns about mixing bool and int in ==)
        return std::cmp_equal(static_cast<int>(actual), expected);
    } else if constexpr (Integer<A> && std::same_as<E, bool>) {
        return std::cmp_equal(actual, static_cast<int>(expected));
    } else if constexpr (std::is_floating_point_v<A> && std::is_floating_point_v<E>) {
        using T = std::conditional_t<std::same_as<A, float> && std::same_as<E, float>, float, double>;
        return floating_equal<T>(static_cast<T>(actual), static_cast<T>(expected));
    } else if constexpr (std::is_convertible_v<const A&, std::string_view> && std::is_convertible_v<const E&, std::string_view>) {
        return std::string_view(actual) == std::string_view(expected);
    } else {
        return actual == expected;
    }
}

/** @return Whether the check holds; reports a failure of the running function when it does not. */
template<typename A, typename E>
bool compare(const A& actual, const E& expected, const char* actualText, const char* expectedText, const char* file, int line)
{
    if (equal(actual, expected)) {
        return true;
    }
    fail(std::string("Compared values are not the same\n   Actual   (") + actualText + "): " + to_text(actual) + "\n   Expected (" + expectedText +
             "): " + to_text(expected),
         file, line);
    return false;
}

inline std::string message_of(std::string_view message)
{
    return std::string(message);
}

inline std::string message_of(const char* message)
{
    return message != nullptr ? std::string(message) : std::string();
}

/** The value of a column of the current row. */
template<typename T>
const T& fetch(const char* name, const char* file, int line)
{
    State& s = state();
    if (s.table == nullptr || s.row == nullptr) {
        std::fprintf(stderr, "%s(%d): MNE_FETCH(%s) outside a data-driven function\n", file, line, name);
        std::abort();
    }
    for (std::size_t c = 0; c < s.table->columns.size(); ++c) {
        if (s.table->columns[c].name == name) {
            const T* value = std::any_cast<T>(&s.row->values.at(c));
            if (value == nullptr) {
                std::fprintf(stderr, "%s(%d): MNE_FETCH(%s): the column holds %s, not %s\n", file, line, name, s.table->columns[c].type->name(),
                             typeid(T).name());
                std::abort();
            }
            return *value;
        }
    }
    std::fprintf(stderr, "%s(%d): MNE_FETCH: no column '%s'\n", file, line, name);
    std::abort();
}

/** One function of a suite as the runner sees it. */
template<typename Suite>
struct Function
{
    const char* name;
    void (*run)(Suite&);
    void (*data)(Suite&);
};

} // namespace detail

//=============================================================================================================
/**
 * Adds a column of values of type @p T to the table of the data-driven function being filled.
 *
 * @param[in] name   The name MNE_FETCH reads the column by.
 *
 * @since 3.0.0
 */
template<typename T>
void add_column(const char* name)
{
    detail::Column column{name, &typeid(T), {}};
    if constexpr (std::is_arithmetic_v<T>) {
        // A number of another arithmetic type becomes one of the column's type, as a literal in a row often is
        column.convert = [](std::any& value) {
            const auto as = [&value]<typename V>(V*) -> bool {
                if (const V* v = std::any_cast<V>(&value)) {
                    value = static_cast<T>(*v);
                    return true;
                }
                return false;
            };
            return as(static_cast<int*>(nullptr)) || as(static_cast<long*>(nullptr)) || as(static_cast<long long*>(nullptr)) ||
                as(static_cast<unsigned*>(nullptr)) || as(static_cast<unsigned long*>(nullptr)) || as(static_cast<unsigned long long*>(nullptr)) ||
                as(static_cast<double*>(nullptr)) || as(static_cast<float*>(nullptr)) || as(static_cast<bool*>(nullptr));
        };
    }
    detail::state().building.columns.push_back(std::move(column));
}

//=============================================================================================================
/**
 * A row of the table being filled; its values follow with operator<< in the order of the columns.
 *
 * @since 3.0.0
 */
class RowBuilder
{
public:
    explicit RowBuilder(std::string tag)
    {
        detail::state().building.rows.push_back(detail::Row{std::move(tag), {}});
    }

    template<typename T>
    RowBuilder& operator<<(T&& value)
    {
        detail::Table& table = detail::state().building;
        detail::Row& row = table.rows.back();
        const std::size_t c = row.values.size();
        if (c >= table.columns.size()) {
            std::fprintf(stderr, "row '%s' has more values than the table has columns\n", row.tag.c_str());
            std::abort();
        }
        using V = std::decay_t<T>;
        std::any held;
        if constexpr (std::is_array_v<std::remove_reference_t<T>> || std::is_same_v<V, const char*> || std::is_same_v<V, char*>) {
            held = std::string(value);
        } else {
            held = V(std::forward<T>(value));
        }
        const detail::Column& column = table.columns[c];
        if (held.type() != *column.type && !(column.convert && column.convert(held))) {
            std::fprintf(stderr, "row '%s': the value of column '%s' is %s, not %s\n", row.tag.c_str(), column.name.c_str(), held.type().name(),
                         column.type->name());
            std::abort();
        }
        row.values.push_back(std::move(held));
        return *this;
    }
};

//=============================================================================================================
/**
 * Starts a row of the table being filled.
 *
 * @param[in] tag   The name of the row, shown in the output as Suite::function(tag).
 *
 * @since 3.0.0
 */
inline RowBuilder new_row(std::string tag)
{
    return RowBuilder(std::move(tag));
}

//=============================================================================================================
/**
 * Starts a row whose tag is formatted as printf does.
 *
 * @since 3.0.0
 */
inline RowBuilder add_row(const char* format, ...)
{
    std::va_list arguments;
    va_start(arguments, format);
    std::va_list copy;
    va_copy(copy, arguments);
    const int length = std::vsnprintf(nullptr, 0, format, copy);
    va_end(copy);
    std::string tag(static_cast<std::size_t>(std::max(length, 0)), '\0');
    std::vsnprintf(tag.data(), tag.size() + 1, format, arguments);
    va_end(arguments);
    return RowBuilder(std::move(tag));
}

//=============================================================================================================
/**
 * @return The tag of the row the running function uses, empty for a function without data.
 *
 * @since 3.0.0
 */
inline const std::string& current_data_tag()
{
    return detail::state().tag;
}

//=============================================================================================================
/**
 * @return Whether a check of the running function (and row) failed.
 *
 * @since 3.0.0
 */
inline bool current_test_failed()
{
    return detail::state().failed;
}

//=============================================================================================================
/**
 * Qt's qFuzzyCompare: equal up to a relative 1e-12 (double) or 1e-5 (float); not for values near zero.
 *
 * @param[in] a   A value.
 * @param[in] b   The value it is compared with.
 *
 * @return Whether @p a and @p b are equal up to the relative tolerance.
 *
 * @since 3.0.0
 */
template<std::floating_point T>
bool fuzzy_compare(T a, T b)
{
    return detail::fuzzy_compare(a, b);
}

//=============================================================================================================
/**
 * Qt's qFuzzyIsNull: at most 1e-12 (double) or 1e-5 (float) from zero.
 *
 * @param[in] value   A value.
 *
 * @return Whether @p value is zero up to the absolute tolerance.
 *
 * @since 3.0.0
 */
template<std::floating_point T>
bool fuzzy_is_null(T value)
{
    return detail::fuzzy_is_null(value);
}

//=============================================================================================================
/**
 * The home folder, as Qt's QDir::homePath(): HOME, on Windows USERPROFILE; for the data a test looks for in
 * ~/mne_data.
 *
 * @return The home folder in UTF-8 with forward slashes, or an empty string if the variable is not set.
 *
 * @since 3.0.0
 */
inline std::string home_path()
{
#ifdef _WIN32
    const char* name = "USERPROFILE";
#else
    const char* name = "HOME";
#endif
    const char* value = std::getenv(name); // NOLINT(concurrency-mt-unsafe): read-only, no setenv here
    std::string path = value != nullptr ? value : "";
    std::ranges::replace(path, '\\', '/');
    return path;
}

//=============================================================================================================
/**
 * An environment variable of this process, as Qt's qEnvironmentVariable().
 *
 * @param[in] name   The variable.
 *
 * @return Its value, or an empty string if it is not set.
 *
 * @since 3.0.0
 */
inline std::string environment_variable(const std::string& name)
{
    const char* value = std::getenv(name.c_str()); // NOLINT(concurrency-mt-unsafe): read-only, tests change it before threads start
    return value != nullptr ? value : "";
}

//=============================================================================================================
/**
 * Sets an environment variable of this process, as Qt's qputenv(); for the settings folder or the data a test points
 * the code under test to.
 *
 * @param[in] name    The variable.
 * @param[in] value   Its value.
 *
 * @return Whether the variable was set.
 *
 * @since 3.0.0
 */
inline bool set_environment(const std::string& name, const std::string& value)
{
#ifdef _WIN32
    return _putenv_s(name.c_str(), value.c_str()) == 0;
#else
    return setenv(name.c_str(), value.c_str(), 1) == 0; // NOLINT(concurrency-mt-unsafe): tests set it before threads start
#endif
}

//=============================================================================================================
/**
 * Removes an environment variable of this process, as Qt's qunsetenv().
 *
 * @param[in] name   The variable.
 *
 * @return Whether the variable is unset.
 *
 * @since 3.0.0
 */
inline bool unset_environment(const std::string& name)
{
#ifdef _WIN32
    return _putenv_s(name.c_str(), "") == 0;
#else
    return unsetenv(name.c_str()) == 0; // NOLINT(concurrency-mt-unsafe): tests change it before threads start
#endif
}

//=============================================================================================================
/**
 * The time limit of the test: MNE_TEST_TIMEOUT, which mne_add_test() sets to the test's TIMEOUT.
 *
 * @return The time limit; 3600 s, the longest TIMEOUT, when the test runs without CTest.
 *
 * @since 3.0.0
 */
inline std::chrono::seconds time_limit()
{
    const std::string value = environment_variable("MNE_TEST_TIMEOUT");
    char* end = nullptr;
    const long seconds = std::strtol(value.c_str(), &end, 10);
    return std::chrono::seconds(!value.empty() && end != nullptr && *end == '\0' && seconds > 0 ? seconds : 3600);
}

//=============================================================================================================
/**
 * @return When the test started: the first call, which run() makes before the first function.
 *
 * @since 3.0.0
 */
inline std::chrono::steady_clock::time_point started()
{
    static const std::chrono::steady_clock::time_point at = std::chrono::steady_clock::now();
    return at;
}

//=============================================================================================================
/**
 * The deadline of a wait that may take long on a slow runner (a replay, a job): nine tenths of the test's time limit
 * after it started. A wait derived from it gets more time where the TIMEOUT gives more, and still ends early enough to
 * report what it waited for before CTest ends the test.
 *
 * @return The deadline.
 *
 * @since 3.0.0
 */
inline std::chrono::steady_clock::time_point deadline()
{
    return started() + time_limit() * 9 / 10;
}

//=============================================================================================================
/**
 * @return The time until deadline(); zero once it has passed.
 *
 * @since 3.0.0
 */
inline std::chrono::seconds time_left()
{
    const auto left = std::chrono::duration_cast<std::chrono::seconds>(deadline() - std::chrono::steady_clock::now());
    return std::max(left, std::chrono::seconds(0));
}

//=============================================================================================================
/**
 * Runs the functions of a suite; MNE_TEST_MAIN calls it.
 *
 * @since 3.0.0
 */
template<typename Suite>
int run(const char* suiteName, std::vector<detail::Function<Suite>> functions, int argc, char** argv)
{
    static_cast<void>(started());
    detail::State& s = detail::state();
    s.suite = suiteName;
    std::vector<std::string> selected;
    for (int i = 1; i < argc; ++i) {
        const std::string_view argument = argv[i];
        if (argument == "-functions") {
            for (const detail::Function<Suite>& function : functions) {
                std::cout << function.name << "()\n";
            }
            return 0;
        }
        if (argument == "-o" && i + 1 < argc) {
            std::string target = argv[++i];
            target = target.substr(0, target.find(','));
            if (target != "-") {
                s.log.open(target);
            }
        } else if (!argument.empty() && argument.front() == '-') {
            // Options of Qt Test that change nothing here (-silent, -v1, -maxwarnings ...)
            if ((argument == "-maxwarnings" || argument == "-eventdelay" || argument == "-keydelay" || argument == "-mousedelay") && i + 1 < argc) {
                ++i;
            }
        } else {
            selected.emplace_back(argument.substr(0, argument.find(':')));
        }
    }
    for (const std::string& name : selected) {
        if (std::ranges::none_of(functions, [&name](const detail::Function<Suite>& function) { return name == function.name; })) {
            std::cerr << "Unknown test function: " << name << "(). Possible matches: -functions lists them\n";
            return 1;
        }
    }

    detail::out("********* Start testing of " + s.suite + " *********");
    auto suite = std::make_unique<Suite>();
    const auto hook = [&](const char* name, void (*member)(Suite&)) -> bool {
        s.function = name;
        s.tag.clear();
        s.failed = false;
        s.skipped = false;
        member(*suite);
        if (s.failed) {
            ++s.failed_functions;
        } else if (s.skipped) {
            ++s.skipped_functions;
        } else {
            detail::out("PASS   : " + detail::current_name());
            ++s.passed_functions;
        }
        return !s.failed && !s.skipped;
    };
    bool run_all = true;
    if constexpr (requires(Suite & t) { t.initTestCase(); }) {
        run_all = hook("initTestCase", [](Suite& t) { t.initTestCase(); });
    }
    if (run_all) {
        for (const detail::Function<Suite>& function : functions) {
            if (!selected.empty() && std::ranges::find(selected, function.name) == selected.end()) {
                continue;
            }
            detail::Table table;
            if (function.data != nullptr) {
                s.building = {};
                function.data(*suite);
                table = std::move(s.building);
                s.building = {};
            }
            const std::size_t rows = function.data != nullptr ? table.rows.size() : 1;
            for (std::size_t r = 0; r < rows; ++r) {
                s.function = function.name;
                s.table = function.data != nullptr ? &table : nullptr;
                s.row = function.data != nullptr ? &table.rows[r] : nullptr;
                s.tag = function.data != nullptr ? table.rows[r].tag : std::string();
                s.failed = false;
                s.skipped = false;
                if constexpr (requires(Suite & t) { t.init(); }) {
                    suite->init();
                }
                if (!s.failed && !s.skipped) {
                    function.run(*suite);
                }
                if constexpr (requires(Suite & t) { t.cleanup(); }) {
                    const bool failed = s.failed;
                    const bool skipped = s.skipped;
                    suite->cleanup();
                    s.failed = s.failed || failed;
                    s.skipped = skipped;
                }
                if (s.failed) {
                    ++s.failed_functions;
                } else if (s.skipped) {
                    ++s.skipped_functions;
                } else {
                    detail::out("PASS   : " + detail::current_name());
                    ++s.passed_functions;
                }
                s.table = nullptr;
                s.row = nullptr;
            }
        }
    }
    if constexpr (requires(Suite & t) { t.cleanupTestCase(); }) {
        hook("cleanupTestCase", [](Suite& t) { t.cleanupTestCase(); });
    }
    suite.reset();
    s.failed_functions += s.check_failures > 0 && s.failed_functions == 0 ? 1 : 0;
    detail::out("Totals: " + std::to_string(s.passed_functions) + " passed, " + std::to_string(s.failed_functions) + " failed, " +
                std::to_string(s.skipped_functions) + " skipped");
    detail::out("********* Finished testing of " + s.suite + " *********");
    return std::min(s.failed_functions, 127);
}

} // namespace mne::test

//=============================================================================================================
// MACROS
//=============================================================================================================

/** A test function of the suite (in MNE_TEST_MAIN). @since 3.0.0 */
#define MNE_TEST(function)                                                \
    mne::test::detail::Function<MneTestSuite>                             \
    {                                                                     \
        #function, [](MneTestSuite& suite) { suite.function(); }, nullptr \
    }

/** A data-driven test function: function_data() fills its table (in MNE_TEST_MAIN). @since 3.0.0 */
#define MNE_TEST_DATA(function)                                   \
    mne::test::detail::Function<MneTestSuite>                     \
    {                                                             \
        #function, [](MneTestSuite& suite) { suite.function(); }, \
            [](MneTestSuite& suite) {                             \
                suite.function##_data();                          \
            }                                                     \
    }

/** The main function of a test executable: runs the test functions of @p Suite in the order given. @since 3.0.0 */
#define MNE_TEST_MAIN(Suite, ...)                                                                                       \
    int main(int argc, char** argv)                                                                                     \
    {                                                                                                                   \
        using MneTestSuite = Suite;                                                                                     \
        return mne::test::run<Suite>(#Suite, std::vector<mne::test::detail::Function<Suite>>{__VA_ARGS__}, argc, argv); \
    }

/** Ends the running function with a failure unless @p condition holds. @since 3.0.0 */
#define MNE_VERIFY(condition)                                                                   \
    do {                                                                                        \
        if (!static_cast<bool>(condition)) {                                                    \
            mne::test::detail::fail("'" #condition "' returned FALSE. ()", __FILE__, __LINE__); \
            return;                                                                             \
        }                                                                                       \
    } while (false)

/** Ends the running function with a failure and @p message unless @p condition holds. @since 3.0.0 */
#define MNE_VERIFY2(condition, message)                                                                                            \
    do {                                                                                                                           \
        if (!static_cast<bool>(condition)) {                                                                                       \
            mne::test::detail::fail("'" #condition "' returned FALSE. (" + mne::test::detail::message_of(message) + ")", __FILE__, \
                                    __LINE__);                                                                                     \
            return;                                                                                                                \
        }                                                                                                                          \
    } while (false)

/** Ends the running function with a failure unless @p actual equals @p expected (floating point as Qt Test). @since 3.0.0 */
#define MNE_COMPARE(actual, expected)                                                                    \
    do {                                                                                                 \
        if (!mne::test::detail::compare((actual), (expected), #actual, #expected, __FILE__, __LINE__)) { \
            return;                                                                                      \
        }                                                                                                \
    } while (false)

/** Counts a failure of the running function and goes on unless @p condition holds; usable in any function. @since 3.0.0 */
#define MNE_CHECK(condition)                                                             \
    do {                                                                                 \
        if (!static_cast<bool>(condition)) {                                             \
            ++mne::test::detail::state().check_failures;                                 \
            mne::test::detail::fail("CHECK(" #condition ") failed", __FILE__, __LINE__); \
        }                                                                                \
    } while (false)

/** Ends the running function as skipped, with the reason @p message. @since 3.0.0 */
#define MNE_SKIP(message)                                                                                                       \
    do {                                                                                                                        \
        mne::test::detail::state().skipped = true;                                                                              \
        mne::test::detail::out("SKIP   : " + mne::test::detail::current_name() + " " + mne::test::detail::message_of(message)); \
        mne::test::detail::out(mne::test::detail::location(__FILE__, __LINE__));                                                \
        return;                                                                                                                 \
    } while (false)

/** Ends the running function with a failure and @p message. @since 3.0.0 */
#define MNE_FAIL(message)                                                                    \
    do {                                                                                     \
        mne::test::detail::fail(mne::test::detail::message_of(message), __FILE__, __LINE__); \
        return;                                                                              \
    } while (false)

/** Declares @p name as the value of the column @p name of the current row. @since 3.0.0 */
#define MNE_FETCH(Type, name) const Type& name = mne::test::detail::fetch<Type>(#name, __FILE__, __LINE__)

/** Polls @p condition every 10 ms until it holds or @p timeout_ms have passed; then as MNE_VERIFY. @since 3.0.0 */
#define MNE_TRY_VERIFY_WITH_TIMEOUT(condition, timeout_ms)                                                  \
    do {                                                                                                    \
        const auto mneTestUntil = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms); \
        while (!static_cast<bool>(condition) && std::chrono::steady_clock::now() < mneTestUntil) {          \
            std::this_thread::sleep_for(std::chrono::milliseconds(10));                                     \
        }                                                                                                   \
        MNE_VERIFY(condition);                                                                              \
    } while (false)

/** MNE_TRY_VERIFY_WITH_TIMEOUT with Qt Test's 5 s. @since 3.0.0 */
#define MNE_TRY_VERIFY(condition) MNE_TRY_VERIFY_WITH_TIMEOUT(condition, 5000)

/** Polls until @p condition holds or @p timeout_ms have passed; then as MNE_VERIFY2 with @p message. @since 3.0.0 */
#define MNE_TRY_VERIFY2_WITH_TIMEOUT(condition, message, timeout_ms)                                        \
    do {                                                                                                    \
        const auto mneTestUntil = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms); \
        while (!static_cast<bool>(condition) && std::chrono::steady_clock::now() < mneTestUntil) {          \
            std::this_thread::sleep_for(std::chrono::milliseconds(10));                                     \
        }                                                                                                   \
        MNE_VERIFY2(condition, message);                                                                    \
    } while (false)

/** MNE_TRY_VERIFY2_WITH_TIMEOUT with Qt Test's 5 s. @since 3.0.0 */
#define MNE_TRY_VERIFY2(condition, message) MNE_TRY_VERIFY2_WITH_TIMEOUT(condition, message, 5000)

/** Polls until @p actual equals @p expected or @p timeout_ms have passed; then as MNE_COMPARE. @since 3.0.0 */
#define MNE_TRY_COMPARE_WITH_TIMEOUT(actual, expected, timeout_ms)                                                   \
    do {                                                                                                             \
        const auto mneTestUntil = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);          \
        while (!mne::test::detail::equal((actual), (expected)) && std::chrono::steady_clock::now() < mneTestUntil) { \
            std::this_thread::sleep_for(std::chrono::milliseconds(10));                                              \
        }                                                                                                            \
        MNE_COMPARE(actual, expected);                                                                               \
    } while (false)

/** MNE_TRY_COMPARE_WITH_TIMEOUT with Qt Test's 5 s. @since 3.0.0 */
#define MNE_TRY_COMPARE(actual, expected) MNE_TRY_COMPARE_WITH_TIMEOUT(actual, expected, 5000)

/** Ends the running function with a failure unless the statement after @p ExceptionType throws one. @since 3.0.0 */
#define MNE_VERIFY_THROWS_EXCEPTION(ExceptionType, ...)                                                                        \
    do {                                                                                                                       \
        bool mneTestThrown = false;                                                                                            \
        try {                                                                                                                  \
            __VA_ARGS__;                                                                                                       \
        } catch (const ExceptionType&) {                                                                                       \
            mneTestThrown = true;                                                                                              \
        } catch (...) {                                                                                                        \
            mne::test::detail::fail("Expected exception of type " #ExceptionType " to be thrown but another exception caught", \
                                    __FILE__, __LINE__);                                                                       \
            return;                                                                                                            \
        }                                                                                                                      \
        if (!mneTestThrown) {                                                                                                  \
            mne::test::detail::fail("Expected exception of type " #ExceptionType " to be thrown but no exception caught",      \
                                    __FILE__, __LINE__);                                                                       \
            return;                                                                                                            \
        }                                                                                                                      \
    } while (false)

#endif // MNE_TESTS_MNE_TEST_H
