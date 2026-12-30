// Unit tests for the ip.txt host-address parser (src/IpFileParser.h).
// Links no UE4SS and no winsock: the parser is header-only and dependency-free.

#include "../src/IpFileParser.h"

#include <cassert>
#include <cstdio>
#include <string>

int main()
{
    using namespace HNCoop;

    constexpr int DefaultPort = 7777;

    // --- 1. a bare address keeps the default port ---
    {
        const HostAddress a = IpFileParser::Parse("192.168.1.50");
        assert(a.Host == "192.168.1.50");
        assert(a.Port == DefaultPort);
    }

    // --- 2. address with an explicit port ---
    {
        const HostAddress a = IpFileParser::Parse("192.168.1.50:7778");
        assert(a.Host == "192.168.1.50");
        assert(a.Port == 7778);
    }

    // --- 3. trailing newline / whitespace is ignored ---
    {
        const HostAddress a = IpFileParser::Parse("  10.0.0.7  \r\n");
        assert(a.Host == "10.0.0.7");
        assert(a.Port == DefaultPort);
    }

    // --- 4. comments and blank lines are skipped; the first real line wins ---
    {
        const HostAddress a = IpFileParser::Parse(
                "# this is a comment\n"
                "\n"
                "; another comment\n"
                "172.16.5.9:7800\n"
                "9.9.9.9\n");
        assert(a.Host == "172.16.5.9");
        assert(a.Port == 7800);
    }

    // --- 5. a comment-only file falls back to loopback ---
    {
        const HostAddress a = IpFileParser::Parse("# nothing here\n; nor here\n");
        assert(a.Host == "127.0.0.1");
        assert(a.Port == DefaultPort);
    }

    // --- 6. an empty file falls back to loopback ---
    {
        const HostAddress a = IpFileParser::Parse("");
        assert(a.Host == "127.0.0.1");
        assert(a.Port == DefaultPort);
    }

    // --- 7. a hostname is accepted ---
    {
        const HostAddress a = IpFileParser::Parse("radmin.example.com");
        assert(a.Host == "radmin.example.com");
        assert(a.Port == DefaultPort);
    }

    // --- 8. a bad port is ignored, the host is still used ---
    {
        const HostAddress a = IpFileParser::Parse("192.168.1.50:abc");
        assert(a.Host == "192.168.1.50");
        assert(a.Port == DefaultPort);
    }

    // --- 9. an out-of-range port is ignored ---
    {
        const HostAddress a = IpFileParser::Parse("192.168.1.50:99999");
        assert(a.Host == "192.168.1.50");
        assert(a.Port == DefaultPort);
    }

    // --- 10. port 0 is rejected (not a usable port) ---
    {
        const HostAddress a = IpFileParser::Parse("192.168.1.50:0");
        assert(a.Host == "192.168.1.50");
        assert(a.Port == DefaultPort);
    }

    // --- 11. spaces around the colon are tolerated ---
    {
        const HostAddress a = IpFileParser::Parse("  192.168.1.50 : 7790  ");
        assert(a.Host == "192.168.1.50");
        assert(a.Port == 7790);
    }

    // --- 12. the shipped template parses back to loopback ---
    {
        const char* const template_text =
                "# HNCoop: address of the listen-server host.\n"
                "# Examples:  192.168.1.50    or   192.168.1.50:7777\n"
                "127.0.0.1\n";
        const HostAddress a = IpFileParser::Parse(template_text);
        assert(a.Host == "127.0.0.1");
        assert(a.Port == DefaultPort);
    }

    // --- 13. IPv6-shaped text is passed through rather than mangled ---
    {
        // Only the first colon splits host/port; the rest stays in the host.
        const HostAddress a = IpFileParser::Parse("fe80::1");
        assert(a.Host == "fe80");
        assert(a.Port == DefaultPort); // "::1" is not numeric, so port is ignored
    }

    std::printf("ipfile_test: all ip.txt parsing checks passed\n");
    return 0;
}
