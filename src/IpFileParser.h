// HNCoop - parser for the "ip.txt" host-address file.
//
// Kept separate from MultiplayerManager so the parsing rules can be unit-tested
// without linking against UE4SS / the game.
//
// File format (first non-empty, non-comment line wins):
//
//   # comment
//   192.168.1.50            -> host only, port defaults to 7777
//   192.168.1.50:7778       -> host and port
//   radmin.example.com:7777 -> a hostname is accepted as-is
//
// A leading '#' or ';' starts a comment. Surrounding whitespace is ignored.

#pragma once

#include <string>
#include <string_view>

namespace HNCoop
{
    struct HostAddress
    {
        std::string Host{"127.0.0.1"};
        int Port{7777};
    };

    namespace IpFileParser
    {
        // Trims ASCII whitespace from both ends.
        inline std::string_view Trim(std::string_view text)
        {
            while (!text.empty() && (text.front() == ' ' || text.front() == '\t' ||
                                     text.front() == '\r' || text.front() == '\n'))
            {
                text.remove_prefix(1);
            }
            while (!text.empty() && (text.back() == ' ' || text.back() == '\t' ||
                                     text.back() == '\r' || text.back() == '\n'))
            {
                text.remove_suffix(1);
            }
            return text;
        }

        // Parses the contents of an ip.txt file. Never fails: anything
        // unparseable falls back to 127.0.0.1:7777.
        inline HostAddress Parse(std::string_view text)
        {
            HostAddress result{};

            size_t line_start = 0;
            while (line_start <= text.size())
            {
                size_t line_end = text.find('\n', line_start);
                const bool last_line = (line_end == std::string_view::npos);
                if (last_line)
                {
                    line_end = text.size();
                }

                const std::string_view line = Trim(text.substr(line_start, line_end - line_start));

                // Comments start with '#' or ';'.
                if (!line.empty() && line.front() != '#' && line.front() != ';')
                {
                    const size_t colon = line.find(':');
                    if (colon == std::string_view::npos)
                    {
                        result.Host.assign(line);
                    }
                    else
                    {
                        result.Host.assign(Trim(line.substr(0, colon)));

                        const std::string_view port_text = Trim(line.substr(colon + 1));
                        int parsed_port = 0;
                        bool valid = !port_text.empty();
                        for (char c : port_text)
                        {
                            if (c < '0' || c > '9')
                            {
                                valid = false;
                                break;
                            }
                            parsed_port = parsed_port * 10 + (c - '0');
                            if (parsed_port > 65535)
                            {
                                valid = false;
                                break;
                            }
                        }
                        if (valid && parsed_port > 0)
                        {
                            result.Port = parsed_port;
                        }
                    }

                    if (!result.Host.empty())
                    {
                        return result;
                    }
                }

                if (last_line)
                {
                    break;
                }
                line_start = line_end + 1;
            }

            return result;
        }
    } // namespace IpFileParser
} // namespace HNCoop
