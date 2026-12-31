#pragma once
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace next {

/// Name of the pipe of a keeper: "NextKeep-<id>".
std::string KeeperPipe(const std::string& id);
/// The empty file that a keeper leaves when it ends because no window came for too long.
std::filesystem::path MarkOfAlone(const std::filesystem::path& store, const std::string& id);

/// One end of the line between a window and the keeper of a program (docs/specs/nexthost.md, Keepers). Both speak at any time, so one
/// thread can read while another one writes. Each message is a line that begins with a word: "send <text>", "line 12 <text>".
class KeptPipe {
public:
    /// Takes the end of a pipe, null for none, and closes it.
    explicit KeptPipe(void* pipe);
    ~KeptPipe();
    KeptPipe(const KeptPipe&) = delete;
    KeptPipe& operator=(const KeptPipe&) = delete;

    /// A place for a window in the pipe of a keeper. Null when another program has the pipe, for the first place, or when Windows refuses.
    static void* Place(const std::string& id, bool isFirst);
    /// The end of a window. Null when nobody has the pipe, or when all its places are taken at this moment.
    static void* Connect(const std::string& id);
    static bool IsThere(const std::string& id);

    /// Waits until a window takes this place.
    bool WaitForWindow();
    /// The next line. Nothing when the other end is gone, or after Stop.
    std::optional<std::string> ReadLine();
    /// Waits until all of it is in the pipe. False when the other end is gone, or after Stop.
    bool Write(std::string_view text);
    /// Ends what waits here, from any thread, and nothing goes through after it.
    void Stop();

    /// The program at the other end, as Windows says it. 0 when it is not known.
    unsigned long Window() const;
    unsigned long Keeper() const;

private:
    /// Begins some work and waits for its end. Gives its bytes, and nothing when it did not come to its end.
    template <typename Begin>
    std::optional<unsigned long> Finish(void* event, Begin begin);

    void* m_pipe;
    void *m_isRead, *m_isWritten, *m_stops;
    std::mutex m_writes;
    std::string m_pending;
};

/// Any bytes as a text without an end of line, for a message, and back.
std::string InOneLine(std::string_view bytes);
std::string FromOneLine(std::string_view line);
/// The word of a message, which is taken off from it.
std::string_view TakeWord(std::string_view& message);

} // namespace next
