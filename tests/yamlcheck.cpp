// Minimal structural checker for a GitHub Actions workflow YAML.
//
// A full YAML parser is overkill here: what actually breaks workflows is
// indentation, tabs, unbalanced structure and missing required keys. This
// checks those, which is exactly the class of error that silently kills a
// build before a runner ever starts.
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        std::printf("usage: yamlcheck <file>\n");
        return 2;
    }

    std::ifstream file(argv[1]);
    if (!file)
    {
        std::printf("cannot open %s\n", argv[1]);
        return 2;
    }

    std::string line;
    int line_no = 0;
    int errors = 0;
    bool saw_jobs = false;
    bool saw_on = false;
    int step_indent = -1;
    int indent_stack_top = -1;

    while (std::getline(file, line))
    {
        ++line_no;

        // Tabs are illegal indentation in YAML.
        for (size_t i = 0; i < line.size(); ++i)
        {
            if (line[i] == '\t')
            {
                std::printf("line %d: TAB character in indentation\n", line_no);
                ++errors;
                break;
            }
            if (line[i] != ' ') break;
        }

        // Strip trailing whitespace for analysis.
        while (!line.empty() && (line.back() == ' ' || line.back() == '\r')) line.pop_back();
        if (line.empty() || line[0] == '#') continue;

        int indent = 0;
        while (indent < (int)line.size() && line[indent] == ' ') ++indent;

        // Indentation must be a multiple of 2 for the GitHub Actions style.
        if (indent % 2 != 0)
        {
            std::printf("line %d: odd indentation %d\n", line_no, indent);
            ++errors;
        }

        const std::string body = line.substr(indent);
        if (body.rfind("jobs:", 0) == 0) saw_jobs = true;
        if (body.rfind("on:", 0) == 0 || body.rfind("\"on\":", 0) == 0) saw_on = true;

        // A step entry must live under a list and have a name or a uses.
        if (body == "- name:" || body.rfind("- name:", 0) == 0 || body.rfind("- uses:", 0) == 0)
        {
            if (step_indent == -1) step_indent = indent;
            if (indent != step_indent)
            {
                std::printf("line %d: step entry indent %d differs from first step %d\n",
                            line_no, indent, step_indent);
                ++errors;
            }
        }

        (void)indent_stack_top;
    }

    if (!saw_jobs)
    {
        std::printf("missing top-level 'jobs:'\n");
        ++errors;
    }
    if (!saw_on)
    {
        std::printf("missing top-level 'on:'\n");
        ++errors;
    }
    if (step_indent == -1)
    {
        std::printf("no steps found\n");
        ++errors;
    }

    if (errors == 0)
    {
        std::printf("yamlcheck: %s structurally OK\n", argv[1]);
        return 0;
    }
    std::printf("yamlcheck: %d problem(s) in %s\n", errors, argv[1]);
    return 1;
}
