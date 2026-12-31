#pragma once
#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace next {

/// A program that talks over its input and output, with its errors apart. Nothing of it waits in the thread that calls: threads of
/// its own look for the program, start it, read and write, and they sleep in Windows while nothing comes.
/// The program and what it starts run below the usual priority, and end with this object or with the editor, however that ends.
class PipedProgram {
public:
    struct Launch {
        std::filesystem::path program;
        std::vector<std::string> arguments;
        std::filesystem::path folder;
        /// Why there is no program to start. Then nothing starts.
        std::string problem;
    };
    /// All of them run in other threads, also a little after this object is gone, so they hold what they use.
    struct Calls {
        std::function<Launch()> find;
        /// What it wrote, in parts as they come. False ends the program.
        std::function<bool(std::string_view)> read;
        /// Once, as the last call: the program and its children are gone, or never came. With the last line of its errors, or why
        /// it did not start.
        std::function<void(std::string)> ended;
    };

    PipedProgram() = default;
    ~PipedProgram() { End(); }
    PipedProgram(const PipedProgram&) = delete;
    PipedProgram& operator=(const PipedProgram&) = delete;

    /// Once. Returns at once, and the calls can come from now on.
    void Start(Calls calls);
    /// `make` gives the text in the thread that writes, so that a large one is not made here. `size` is about how large it is.
    void Write(std::size_t size, std::function<std::string()> make);
    /// About how many bytes the program did not take yet.
    std::size_t Unsent() const;
    /// Closes its input after what is still to write.
    void CloseInput();
    /// Ends the program and its children now. A program that is still being started never runs.
    void End();
    /// The number that Windows gave it. 0 before it runs.
    unsigned long Id() const;

private:
    struct State;
    static void Run(const std::shared_ptr<State>& state, const Calls& calls);
    std::shared_ptr<State> m_state;
};

} // namespace next
