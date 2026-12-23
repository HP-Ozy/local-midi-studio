#pragma once
#include "Library.h"
#include <BinaryData.h>

// A song split into its elements (the Split tab). The work is done by tools/separa.py, which is inside the exe, in a
// Python of its own: a separate program, so it can't disturb the sound. What it needs is in one folder next to the
// instruments; deleting that folder uninstalls it.
namespace Separate
{
struct Element { juce::String name; juce::File file; float db = 0.0f; bool found = false; std::vector<float> peaks; }; // db: from the whole song's level
using Progress = std::function<void (double part, const juce::String& what)>; // called on the thread that runs split()

inline juce::File folder() { return Library::folder().getChildFile ("separator"); }

// For uv: the versions tried together, and for everything they need nothing newer than that day.
inline juce::StringArray packages() { return { "audio-separator[cpu]==0.49.1", "torch==2.11.0", "audioread", "--exclude-newer", "2026-12-13" }; }
inline juce::File installedMark() { return folder().getChildFile ("venv/installed.txt"); } // written last, with what was installed

inline bool installed()
{
    return installedMark().loadFileAsString() == packages().joinIntoString (" ")
           && folder().findChildFiles (juce::File::findFiles, false, "*.ckpt").size() >= 2; // the two models
}

// One split. cancel() works from any thread: it ends the program that is running.
struct Job
{
    void cancel()
    {
        const juce::ScopedLock sl (lock);
        cancelled = true;
        if (process != nullptr) process->kill();
    }
    std::atomic<bool> cancelled { false };
    juce::CriticalSection lock;
    std::unique_ptr<juce::ChildProcess> process;
};

// Runs a program to its end; its lines "@ <0..1> <text>" go to progress. Returns an error message (its last line) or "".
inline juce::String run (Job& job, const juce::StringArray& command, const Progress& progress)
{
    {
        const juce::ScopedLock sl (job.lock);
        if (job.cancelled) return "cancelled";
        job.process = std::make_unique<juce::ChildProcess>();
        if (! job.process->start (command)) return "cannot start " + command[0];
    }
    juce::String last;
    std::string line;
    auto endOfLine = [&]
    {
        const auto text = juce::String::fromUTF8 (line.data(), (int) line.size()).trim();
        line.clear();
        if (text.startsWith ("@ ")) progress (text.substring (2).getDoubleValue(), text.substring (2).fromFirstOccurrenceOf (" ", false, false));
        else if (text.isNotEmpty()) last = text;
    };
    for (char c; job.process->readProcessOutput (&c, 1) == 1;) // one at a time: it waits until the buffer is full
        if (c == '\n') endOfLine(); else line += c;
    endOfLine();
    job.process->waitForProcessToFinish (-1);
    if (job.cancelled) return "cancelled";
    if (job.process->getExitCode() == 0) return {};
    return last.isNotEmpty() ? last : command[0] + " failed";
}

// Background thread. Splits `song` into the new folder `out`: Audio/<element>.wav, <name of out>.lmsong with a track for
// each, elements.json. The first time it installs what it needs. Returns an error message or "".
inline juce::String split (Job& job, const juce::File& song, const juce::File& out, const Progress& progress)
{
    const auto root = folder(), venv = root.getChildFile ("venv"), script = root.getChildFile ("separa.py");
    root.createDirectory();
    if (installedMark().loadFileAsString() != packages().joinIntoString (" "))
    {
        progress (0.0, "Installing the separator (about 3 GB, some minutes, only this time)");
        if (const auto err = run (job, { "uv", "venv", "--clear", "--python", "3.12", venv.getFullPathName() }, progress); err.isNotEmpty())
            return err.startsWith ("cannot start") ? "it needs uv, a free program: install it from https://docs.astral.sh/uv, then restart this app" : err;
        juce::StringArray install { "uv", "pip", "install", "--python", venv.getFullPathName(), "--torch-backend", "auto" }; // auto: for this PC's graphics card
        install.addArray (packages());
        juce::String err;
        for (int tries = 0; tries < 5; ++tries) // an antivirus may be holding a file just written: going again picks up from there
            if (err = run (job, install, progress); err.isEmpty() || job.cancelled) break;
        if (err.isNotEmpty()) return err;
        installedMark().replaceWithText (packages().joinIntoString (" "));
    }
    if (! script.replaceWithData (BinaryData::separa_py, (size_t) BinaryData::separa_pySize)) return "cannot write " + script.getFullPathName();
    return run (job, { venv.getChildFile ("Scripts/python.exe").getFullPathName(), "-X", "utf8", "-W", "ignore", script.getFullPathName(),
                       song.getFullPathName(), out.getFullPathName(), root.getFullPathName() }, progress);
}

// What split() wrote in `out`; empty if it did not finish.
inline std::vector<Element> read (const juce::File& out)
{
    std::vector<Element> all;
    const auto root = juce::JSON::parse (out.getChildFile ("elements.json"));
    if (const auto* list = root["elements"].getArray())
        for (const auto& v : *list)
        {
            Element e { v["name"].toString(), out.getChildFile ("Audio").getChildFile (v["file"].toString()), (float) v["db"], (bool) v["found"], {} };
            if (const auto* peaks = v["peaks"].getArray())
                for (const auto& p : *peaks) e.peaks.push_back (juce::jlimit (0.0f, 1.0f, (float) p));
            all.push_back (std::move (e));
        }
    return all;
}

// The songs split so far, in `folder`: those that finished, the latest first.
inline juce::Array<juce::File> done (const juce::File& folder)
{
    juce::Array<juce::File> all;
    for (const auto& d : folder.findChildFiles (juce::File::findDirectories, false))
        if (d.getChildFile ("elements.json").existsAsFile()) all.add (d);
    std::sort (all.begin(), all.end(), [] (const juce::File& a, const juce::File& b)
               { return a.getChildFile ("elements.json").getLastModificationTime() > b.getChildFile ("elements.json").getLastModificationTime(); });
    return all;
}
} // namespace Separate
