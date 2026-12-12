#include "nv_reg_cap.hpp"

#include <cctype>
#include <cstdlib>
#include <sstream>

namespace bpftime
{
namespace attach
{
namespace reg_cap
{
namespace
{
// The integer right before `suffix` in `line`, or -1.
int number_before(const std::string &line, const std::string &suffix)
{
	auto pos = line.find(suffix);
	if (pos == std::string::npos || pos == 0)
		return -1;
	size_t end = pos;
	while (end > 0 && line[end - 1] == ' ')
		end--;
	size_t start = end;
	while (start > 0 && isdigit((unsigned char)line[start - 1]))
		start--;
	if (start == end)
		return -1;
	return atoi(line.c_str() + start);
}

bool is_name_char(char c)
{
	return isalnum((unsigned char)c) || c == '_' || c == '$' || c == '.';
}
} // namespace

std::map<std::string, entry_usage> parse_info_log(const std::string &log)
{
	std::map<std::string, entry_usage> out;
	std::istringstream in(log);
	std::string line, current;
	bool open = false; // the entry's own lines, before "Used ... registers"
	while (std::getline(in, line)) {
		static const std::string ENTRY = "Compiling entry function '";
		if (auto p = line.find(ENTRY); p != std::string::npos) {
			auto start = p + ENTRY.size();
			auto end = line.find('\'', start);
			current = end == std::string::npos ?
					  std::string() :
					  line.substr(start, end - start);
			if (!current.empty())
				out[current];
			open = !current.empty();
			continue;
		}
		if (!open)
			continue; // device functions' properties follow an entry
		if (int v = number_before(line, "bytes spill stores"); v >= 0)
			out[current].spill_stores = v;
		static const std::string USED = "Used ";
		if (auto p = line.find(USED); p != std::string::npos &&
					      line.find(" registers", p) !=
						      std::string::npos) {
			out[current].registers = atoi(line.c_str() + p + USED.size());
			open = false;
		}
	}
	return out;
}

std::string with_maxnreg(const std::string &ptx, const std::string &kernel,
			 int n, bool *found)
{
	if (found)
		*found = false;
	const std::string head = ".entry " + kernel;
	size_t pos = 0;
	while ((pos = ptx.find(head, pos)) != std::string::npos) {
		size_t after = pos + head.size();
		// the whole name: followed by '(' or space, not a longer name
		if (after < ptx.size() && is_name_char(ptx[after])) {
			pos = after;
			continue;
		}
		size_t open = ptx.find('(', after);
		size_t brace = ptx.find('{', after);
		if (open == std::string::npos || brace == std::string::npos ||
		    open > brace)
			return ptx;
		size_t close = ptx.find(')', open);
		if (close == std::string::npos || close > brace)
			return ptx;
		std::string header = ptx.substr(close + 1, brace - close - 1);
		std::string out;
		static const std::string MAXNREG = ".maxnreg";
		if (auto m = header.find(MAXNREG); m != std::string::npos) {
			size_t v = m + MAXNREG.size();
			while (v < header.size() && isspace((unsigned char)header[v]))
				v++;
			size_t ve = v;
			while (ve < header.size() && isdigit((unsigned char)header[ve]))
				ve++;
			int old = ve > v ? atoi(header.c_str() + v) : 0;
			if (old > 0 && old <= n) {
				if (found)
					*found = true;
				return ptx; // already at or below n
			}
			header = header.substr(0, m) + ".maxnreg " +
				 std::to_string(n) + header.substr(ve);
			out = ptx.substr(0, close + 1) + header + ptx.substr(brace);
		} else {
			out = ptx.substr(0, close + 1) + "\n.maxnreg " +
			      std::to_string(n) + ptx.substr(close + 1);
		}
		if (found)
			*found = true;
		return out;
	}
	return ptx;
}

} // namespace reg_cap
} // namespace attach
} // namespace bpftime
