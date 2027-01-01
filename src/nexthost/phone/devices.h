#pragma once
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace next {

/// A phone, or any other browser, that the person connected with a code.
struct PhoneDevice {
    std::string id;
    std::string name;
    /// Who it is in the network of Tailscale. Empty for a browser of this computer.
    std::string login;
    /// SHA-256 of its token. The token itself is only in the browser.
    std::string proof;
    int64_t paired = 0;
    int64_t seen = 0;
};

/// The phones that may see and answer the agents, and the code that connects one more. Only the thread of the host uses it.
class PhoneDevices {
public:
    void Open(const std::filesystem::path& file);
    const std::vector<PhoneDevice>& All() const { return m_devices; }

    /// A new code, in the place of the one of before. Empty when Windows gives no chance.
    std::string NewCode();
    /// The one that counts now, empty for none.
    std::string Code() const;
    /// Seconds until the code ends.
    int64_t CodeLeft() const;
    /// Takes a code, once. Throws with what the person can do when it is not the right one.
    void TakeCode(const std::string& code);
    /// Keeps a new device and gives its token.
    std::string Add(const std::string& name, const std::string& login);

    /// The device of a token that came from this login. Null for none.
    const PhoneDevice* Find(const std::string& token, const std::string& login);
    void Forget(const std::string& id);
    /// Why the file could not be written, empty when it was.
    const std::string& Problem() const { return m_problem; }

private:
    void Write();

    std::filesystem::path m_file;
    std::vector<PhoneDevice> m_devices;
    std::string m_code;
    int64_t m_codeEnds = 0;
    int m_wrong = 0;
    std::string m_problem;
};

} // namespace next
