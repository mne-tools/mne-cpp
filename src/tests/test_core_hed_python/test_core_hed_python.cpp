//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_core_hed_python.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests HEDSchema, HEDString and HEDAnnotations against MNE-Python 1.13.2 with hedtools 1.3.0.
 *
 * The expected values were generated with MNE-Python 1.13.2 and hedtools 1.3.0 (data/make_hed_oracle.py,
 * hed_oracle.json) against the bundled schema HED 8.3.0: for 4460 strings (MNE-Python's test strings, strings for
 * every validation rule, every tag of the schema on its own, in long form and extended, and each tag that takes a
 * value with values of its value and unit classes) the codes and the printable message of the errors hedtools
 * reports when mne.HEDAnnotations validates them, and the sorted short and long forms of the valid ones; whether
 * pairs of sorted strings are equal; and what mne.HEDAnnotations does with them (sorting, count, repr, crop,
 * append, delete, concatenation with mne.Annotations, the errors).
 *
 * MNE-Python behaviour not implemented here: repr(mne.HEDAnnotations) appends " ..." to every HED string it lists,
 * also where nothing was cut; MNE-CPP appends it only to shortened strings.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/byte_stream.h>
#include <mne/base/json.h>
#include <mne/base/sha256.h>
#include <mne/base/string_utils.h>
#include <mne/core/annotations.h>
#include <mne/core/hed_annotations.h>
#include <mne/core/hed_schema.h>
#include <mne/core/hed_string.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <format>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================

namespace
{

const std::filesystem::path kData = HED_TEST_DATA_DIR;

const JSONDocument& oracle()
{
    static const JSONDocument doc = JSONDocument::from_json(read_text_file(kData / "hed_oracle.json").value_or(std::string()));
    return doc;
}

std::shared_ptr<const HEDSchema> schema()
{
    static const std::shared_ptr<const HEDSchema> loaded = load_hed_schema().value_or(nullptr);
    return loaded;
}

std::vector<std::string> strings_of(const JSONValue& array)
{
    std::vector<std::string> strings;
    for (const JSONValue& value : array.to_array()) {
        strings.push_back(value.to_std_string());
    }
    return strings;
}

std::vector<double> doubles_of(const JSONValue& array)
{
    std::vector<double> values;
    for (const JSONValue& value : array.to_array()) {
        values.push_back(value.to_double());
    }
    return values;
}

/** Annotations from onsets, durations and descriptions. */
Annotations annotations_of(const std::vector<double>& onset, const std::vector<double>& duration, const std::vector<std::string>& description)
{
    Annotations annotations;
    for (std::size_t i = 0; i < onset.size(); ++i) {
        annotations.append(onset[i], duration[i], description[i]);
    }
    return annotations;
}

/** The test strings of MNE-Python's test_hed_annotations. */
struct Values
{
    std::string square = "Sensory-event, Experimental-stimulus, Visual-presentation, (Square, DarkBlue,   (Center-of, Computer-screen))";
    std::string tone = "Sensory-event, Experimental-stimulus, Auditory-presentation, (Tone, Frequency/550 Hz)";
    std::string press = "Agent-action, (Experiment-participant, (Press, Mouse-button))";
    std::string word = "Sensory-event, (Word, Label/Word-look), Auditory-presentation, Visual-presentation";
};

std::vector<double> onsets(const Annotations& annotations)
{
    std::vector<double> values;
    for (const Annotation& annotation : annotations) {
        values.push_back(annotation.onset);
    }
    return values;
}

/** Plain annotations against the oracle's onsets, descriptions and extras. */
bool same_annotations(const Annotations& annotations, const JSONValue& expected)
{
    if (onsets(annotations) != doubles_of(expected["onset"]) || annotations.size() != expected["description"].to_array().size()) {
        return false;
    }
    for (std::size_t i = 0; i < annotations.size(); ++i) {
        const JSONObject& extras = expected["extras"][i].to_object();
        if (annotations[i].description != expected["description"][i].to_string() || annotations[i].extras.size() != extras.size()) {
            return false;
        }
        for (const std::string& key : extras.keys()) {
            const auto found = annotations[i].extras.find(key);
            if (found == annotations[i].extras.end()) {
                return false;
            }
            const JSONValue& value = extras[key];
            const bool same = value.is_string() ? found->second == Annotation::Extra(value.to_std_string()) : found->second == Annotation::Extra(value.to_integer());
            if (!same) {
                return false;
            }
        }
    }
    return true;
}

} // namespace

//=============================================================================================================

class TestCoreHedPython
{
public:
    void loadsBundledSchema()
    {
        MNE_VERIFY(schema() != nullptr);
        MNE_COMPARE(schema()->version(), std::string("8.3.0"));
        // The bundled schema is the one hedtools bundles, unchanged
        const Expected<std::string> xml = read_text_file(resource_path("hed/HED8.3.0.xml"));
        MNE_VERIFY(xml.has_value());
        MNE_COMPARE(to_hex(SHA256::hash(*xml)), oracle()["schema_sha256"].to_std_string());
        // Every form of a path finds the same node; the value node of a tag is a lookup key of its own
        const int sensory = schema()->find_tag("Sensory-event");
        MNE_VERIFY(sensory >= 0);
        MNE_COMPARE(schema()->find_tag("event/SENSORY-EVENT"), sensory);
        MNE_COMPARE(schema()->tags()[static_cast<std::size_t>(sensory)].long_name, std::string("Event/Sensory-event"));
        const int frequency = schema()->find_tag("Frequency/#");
        MNE_VERIFY(frequency >= 0 && schema()->tags()[static_cast<std::size_t>(frequency)].short_name == "Frequency");
        MNE_COMPARE(schema()->find_tag("#"), -1);
        MNE_COMPARE(schema()->allowed_character_sets("nameClass"), (std::vector<std::string>{"letters", "digits", "hyphen", "underscore", "nonascii"}));
        MNE_COMPARE(schema()->tags_with_attribute("unique"), std::vector<std::string>{"Property/Organizational-property/Event-context"});
        // The schema is read once
        MNE_VERIFY(load_hed_schema("8.3.0").value_or(nullptr) == schema());
    }

    void validatesLikeHedtools()
    {
        const JSONArray& strings = oracle()["strings"].to_array();
        MNE_VERIFY(strings.size() > 4000);
        int mismatches = 0;
        for (const JSONValue& record : strings) {
            const std::string text = record["string"].to_std_string();
            HEDString parsed(text, schema());
            const std::vector<HEDIssue> issues = parsed.validate();
            std::vector<std::string> codes;
            for (const HEDIssue& issue : issues) {
                codes.push_back(issue.code);
            }
            std::string problem;
            if (codes != strings_of(record["codes"])) {
                problem = std::format("codes {} instead of {}", join(codes, " "), join(strings_of(record["codes"]), " "));
            } else if (!issues.empty() && printable_hed_issues(issues) != record["message"].to_string()) {
                problem = std::format("message\n{}instead of\n{}", printable_hed_issues(issues), record["message"].to_std_string());
            } else if (issues.empty()) {
                parsed.sort();
                if (parsed.short_form() != record["short"].to_string() || parsed.long_form() != record["long"].to_string()) {
                    problem = std::format("sorted to {} | {}", parsed.short_form(), parsed.long_form());
                }
            }
            if (!problem.empty() && ++mismatches <= 20) {
                std::printf("'%s': %s\n", text.c_str(), problem.c_str());
            }
        }
        MNE_COMPARE(mismatches, 0);
    }

    void comparesLikeHedtools()
    {
        for (const JSONValue& pair : oracle()["pairs"].to_array()) {
            HEDString a(pair["a"].to_string(), schema());
            HEDString b(pair["b"].to_string(), schema());
            a.sort();
            b.sort();
            MNE_VERIFY2((a == b) == pair["equal"].to_bool(), (pair["a"].to_std_string() + " | " + pair["b"].to_std_string()).c_str());
        }
    }

    void annotatesLikeMnePython()
    {
        const JSONValue& expected = oracle()["annotations"];
        const Values values;
        // Sorted by onset on creation
        auto ann = HEDAnnotations::create(annotations_of({3, 2, 1}, {0.1, 0.0, 0.3}, {"d", "c", "a"}), std::vector<std::string>{values.square, values.tone, values.press});
        MNE_VERIFY(ann.has_value());
        MNE_COMPARE(onsets(ann->annotations()), doubles_of(expected["onset"]));
        MNE_COMPARE(ann->hed_strings(), strings_of(expected["hed_string"]));
        MNE_COMPARE(ann->sorted_hed_string(0).original(), values.press);
        std::map<std::string, int, std::less<>> counts;
        for (const std::string& key : expected["count"].to_object().keys()) {
            counts[key] = expected["count"][key].to_int();
        }
        MNE_COMPARE(ann->count(), counts);
        // repr(mne.HEDAnnotations) appends " ..." also where nothing was cut: the first string is listed whole
        std::string summary = expected["repr"].to_std_string();
        for (const char* whole : {"Agent-action,(Experiment-participant,(Mouse-button,Press)) ...", "Auditory-presentation,Experimental-stimulus,Sensory-event ..."}) {
            MNE_VERIFY(summary.find(whole) != std::string::npos);
        }
        summary.replace(summary.find("Press)) ..."), 11, "Press))    ");
        MNE_COMPARE(ann->summary(), summary);
        MNE_VERIFY(ann->summary().find("Auditory-presentation,Experimental-stimulus,Sensory-event ...") != std::string::npos);

        // Appending keeps the order; deleting removes HED strings with their annotations
        HEDAnnotations appended = *ann;
        MNE_VERIFY(appended.append(Annotation{1.5, 0.2, "b", {}, {}, {}}, values.word).has_value());
        MNE_COMPARE(onsets(appended.annotations()), doubles_of(expected["appended"]["onset"]));
        MNE_COMPARE(appended.hed_strings(), strings_of(expected["appended"]["hed_string"]));
        HEDAnnotations deleted = appended;
        deleted.erase({0, 2, 2});
        MNE_COMPARE(onsets(deleted.annotations()), doubles_of(expected["deleted"]["onset"]));
        MNE_COMPARE(deleted.hed_strings(), strings_of(expected["deleted"]["hed_string"]));
        MNE_VERIFY(!(deleted == appended));

        // An invalid string fails with MNE-Python's message and changes nothing
        auto invalid = HEDAnnotations::create(annotations_of({1}, {0.1}, {"a"}), std::vector<std::string>{"foo"});
        MNE_VERIFY(!invalid.has_value() && invalid.error().code == ErrorCode::InvalidArgument);
        MNE_COMPARE(std::string(invalid.error().what()), expected["invalid_message"].to_std_string());
        HEDAnnotations unchanged = *ann;
        MNE_VERIFY(!unchanged.append(Annotation{1.5, 0.2, "b", {}, {}, {}}, "foo").has_value());
        MNE_VERIFY(!unchanged.set_hed_string(0, "foo").has_value());
        MNE_VERIFY(!unchanged.set_hed_string(9, values.word).has_value());
        MNE_VERIFY(unchanged == *ann);
        MNE_VERIFY(unchanged.set_hed_string(0, values.word).has_value());
        MNE_COMPARE(unchanged.hed_strings()[0], values.word);
        MNE_VERIFY(!(unchanged == *ann));
        MNE_VERIFY(ann->set_hed_string(0, values.word).has_value());
        MNE_VERIFY(unchanged == *ann);

        // Extras must not use the reserved keys
        Annotations reserved = annotations_of({1}, {0.1}, {"a"});
        reserved[0].extras["hed_string"] = std::string("bad");
        auto refused = HEDAnnotations::create(reserved, values.tone);
        MNE_VERIFY(!refused.has_value());
        MNE_COMPARE(std::string(refused.error().what()), expected["reserved_message"].to_std_string());
        MNE_VERIFY(!ann->append(reserved[0], values.tone).has_value());

        // One string for every annotation; the numbers must match
        auto single = HEDAnnotations::create(annotations_of({0, 1}, {0.1, 0.1}, {"x", "y"}), values.tone);
        MNE_VERIFY(single.has_value());
        MNE_COMPARE(single->hed_strings(), (std::vector<std::string>{values.tone, values.tone}));
        MNE_VERIFY(!HEDAnnotations::create(annotations_of({0, 1}, {0.1, 0.1}, {"x", "y"}), std::vector<std::string>{values.tone}).has_value());
        MNE_VERIFY(!HEDAnnotations::create(annotations_of({0}, {0.1}, {"x"}), values.tone, "8.2.0").has_value());
    }

    void cropsAndConcatenatesLikeMnePython()
    {
        const JSONValue& expected = oracle()["annotations"];
        const Values values;
        auto ann = HEDAnnotations::create(annotations_of({1, 3, 5, 7}, {0.5, 0.5, 0.5, 0.5}, {"a", "b", "c", "d"}), std::vector<std::string>{values.press, values.tone, values.square, values.word});
        MNE_VERIFY(ann.has_value());
        HEDAnnotations cropped = *ann;
        cropped.crop(2, 6);
        MNE_COMPARE(onsets(cropped.annotations()), doubles_of(expected["crop"]["onset"]));
        MNE_COMPARE(cropped.hed_strings(), strings_of(expected["crop"]["hed_string"]));
        HEDAnnotations clipped = *ann;
        clipped.crop(0.5, 1.25);
        MNE_COMPARE(onsets(clipped.annotations()), doubles_of(expected["crop_clip"]["onset"]));
        MNE_COMPARE(clipped.annotations()[0].duration, expected["crop_clip"]["duration"][0].to_double());
        MNE_COMPARE(clipped.hed_strings(), strings_of(expected["crop_clip"]["hed_string"]));
        HEDAnnotations emptied = *ann;
        emptied.crop(10, 20);
        MNE_VERIFY(emptied.empty() && emptied.hed_strings().empty());

        // HEDAnnotations + Annotations and Annotations + HEDAnnotations are plain annotations with "HED" extras
        Annotations hed_part = annotations_of({0, 1}, {0.1, 0.2}, {"tone", "press"});
        hed_part[0].extras["run"] = std::int64_t{1};
        hed_part[1].extras["run"] = std::int64_t{2};
        auto hed = HEDAnnotations::create(hed_part, std::vector<std::string>{values.tone, values.press});
        MNE_VERIFY(hed.has_value());
        Annotations plain = annotations_of({2, 3}, {0.3, 0.4}, {"plain1", "plain2"});
        plain[0].extras["run"] = std::int64_t{3};
        MNE_VERIFY(same_annotations(hed->merged_with(plain), expected["concatenated"]));
        MNE_VERIFY(same_annotations(hed->merged_with(plain), expected["reversed_concatenated"]));
        MNE_COMPARE(hed->to_annotations()[0].extras.at("HED"), Annotation::Extra(values.tone));

        // HEDAnnotations + HEDAnnotations
        auto lhs = HEDAnnotations::create(annotations_of({0}, {0.1}, {"x"}), values.tone);
        auto rhs = HEDAnnotations::create(annotations_of({1}, {0.1}, {"y"}), values.press);
        MNE_VERIFY(lhs.has_value() && rhs.has_value() && lhs->append(*rhs).has_value());
        MNE_COMPARE(lhs->hed_strings(), (std::vector<std::string>{values.tone, values.press}));
    }

    void summarizesManyStrings()
    {
        // Five distinct strings at most, then how many more; channel-specific if any annotation names channels
        std::vector<std::string> hed_strings = {"Red", "Blue", "Green", "Red, Blue", "Square", "Tone", "Press"};
        Annotations annotations = annotations_of({0, 1, 2, 3, 4, 5, 6}, std::vector<double>(7, 0.0), std::vector<std::string>(7, "x"));
        annotations[0].ch_names = {"EEG 001"};
        auto many = HEDAnnotations::create(annotations, hed_strings);
        MNE_VERIFY(many.has_value());
        std::string expected = oracle()["annotations"]["many_repr"].to_std_string();
        for (std::size_t at = expected.find(" ...  "); at != std::string::npos; at = expected.find(" ...  ")) {
            expected.replace(at, 4, "    ");
        }
        MNE_COMPARE(many->summary(), expected);
        auto empty = HEDAnnotations::create(Annotations(), std::vector<std::string>{});
        MNE_VERIFY(empty.has_value());
        MNE_COMPARE(empty->summary(), std::string("<HEDAnnotations | 0 segments>"));
    }

    void refusesWhatItCannotRead()
    {
        // Only standard schemas from 8.3.0 on are read
        MNE_COMPARE(HEDSchema::parse("<HED version=\"8.2.0\"><schema/></HED>").error().code, ErrorCode::Unsupported);
        MNE_COMPARE(HEDSchema::parse("<HED version=\"1.0.0\" library=\"score\"><schema/></HED>").error().code, ErrorCode::Unsupported);
        MNE_COMPARE(HEDSchema::parse("<HED><schema/></HED>").error().code, ErrorCode::Format);
        MNE_COMPARE(HEDSchema::parse("<other version=\"8.3.0\"/>").error().code, ErrorCode::Format);
        MNE_COMPARE(HEDSchema::parse("<HED version=\"8.3.0\"/>").error().code, ErrorCode::Format);
        MNE_COMPARE(HEDSchema::parse("<HED version=\"8.3.0\"").error().code, ErrorCode::Format);
        MNE_COMPARE(HEDSchema::read(kData / "missing.xml").error().code, ErrorCode::Io);
        MNE_COMPARE(load_hed_schema("8.2.0").error().code, ErrorCode::Unsupported);

        // A minimal schema: inherited extensionAllowed, a value node with a unit class, plurals and SI modifiers
        auto tiny = HEDSchema::parse(R"(<HED version="8.3.0"><schema>
            <node><name>Item</name><attribute><name>extensionAllowed</name></attribute>
              <node><name>Thing</name></node></node>
            <node><name>Length</name><node><name>#</name><attribute><name>takesValue</name></attribute>
              <attribute><name>valueClass</name><value>numericClass</value></attribute>
              <attribute><name>unitClass</name><value>lengthUnits</value></attribute></node></node></schema>
            <unitClassDefinitions><unitClassDefinition><name>lengthUnits</name>
              <unit><name>inch</name></unit><unit><name>metre</name><attribute><name>SIUnit</name></attribute></unit>
              <unit><name>m^2</name><attribute><name>SIUnit</name></attribute><attribute><name>unitSymbol</name></attribute></unit>
            </unitClassDefinition></unitClassDefinitions>
            <unitModifierDefinitions><unitModifierDefinition><name>kilo</name><attribute><name>SIUnitModifier</name></attribute></unitModifierDefinition>
              <unitModifierDefinition><name>k</name><attribute><name>SIUnitSymbolModifier</name></attribute></unitModifierDefinition></unitModifierDefinitions>
            <valueClassDefinitions><valueClassDefinition><name>numericClass</name></valueClassDefinition></valueClassDefinitions>
            <schemaAttributeDefinitions><schemaAttributeDefinition><name>extensionAllowed</name></schemaAttributeDefinition></schemaAttributeDefinitions>
            </HED>)");
        MNE_VERIFY(tiny.has_value());
        const HEDTagEntry& thing = tiny->tags()[static_cast<std::size_t>(tiny->find_tag("thing"))];
        MNE_VERIFY(thing.has_attribute("extensionAllowed"));
        const HEDUnitClass& lengths = tiny->unit_classes().front();
        for (const char* form : {"inch", "inches", "metre", "metres", "kilometre", "kilometres", "m^2", "km^2"}) {
            MNE_VERIFY2(lengths.derived_units.contains(form), form);
        }
        MNE_VERIFY(!lengths.derived_units.contains("kiloinch"));

        // A HED string that is not UTF-8 is reported
        HEDString broken("Red, \xff", schema());
        MNE_COMPARE(broken.validate().front().code, std::string("CHARACTER_INVALID"));
    }
};

//=============================================================================================================

MNE_TEST_MAIN(TestCoreHedPython, MNE_TEST(loadsBundledSchema), MNE_TEST(validatesLikeHedtools), MNE_TEST(comparesLikeHedtools), MNE_TEST(annotatesLikeMnePython), MNE_TEST(cropsAndConcatenatesLikeMnePython),
              MNE_TEST(summarizesManyStrings), MNE_TEST(refusesWhatItCannotRead))
