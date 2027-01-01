#pragma once

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace cacmd::json
{
	enum class Type : uint8_t
	{
		Null,
		Bool,
		Int64,
		Double,
		String,
		Array,
		Object,
	};

	struct Value
	{
		Type type = Type::Null;
		bool boolVal = false;
		int64_t intVal = 0;
		double doubleVal = 0.0;
		std::string strVal;
		std::vector<Value> arrVal;
		std::map<std::string, Value> objVal;

		static Value Null() { return Value{}; }
		static Value Bool(bool b) { Value v; v.type = Type::Bool; v.boolVal = b; return v; }
		static Value Int(int64_t i) { Value v; v.type = Type::Int64; v.intVal = i; return v; }
		static Value Double(double d) { Value v; v.type = Type::Double; v.doubleVal = d; return v; }
		static Value String(std::string s) { Value v; v.type = Type::String; v.strVal = std::move(s); return v; }
		static Value Array() { Value v; v.type = Type::Array; return v; }
		static Value Object() { Value v; v.type = Type::Object; return v; }

		bool IsNull() const { return type == Type::Null; }
		bool IsBool() const { return type == Type::Bool; }
		bool IsInt() const { return type == Type::Int64; }
		bool IsNumber() const { return type == Type::Int64 || type == Type::Double; }
		bool IsString() const { return type == Type::String; }
		bool IsArray() const { return type == Type::Array; }
		bool IsObject() const { return type == Type::Object; }

		double AsDouble() const { return type == Type::Int64 ? static_cast<double>(intVal) : doubleVal; }

		Value const* Find(std::string const& key) const
		{
			if (type != Type::Object) return nullptr;
			auto it = objVal.find(key);
			return it == objVal.end() ? nullptr : &it->second;
		}
	};

	inline std::string EscapeString(std::string const& s)
	{
		std::string out;
		out.reserve(s.size() + 8);
		for (unsigned char c : s)
		{
			switch (c)
			{
			case '"': out += "\\\""; break;
			case '\\': out += "\\\\"; break;
			case '\b': out += "\\b"; break;
			case '\f': out += "\\f"; break;
			case '\n': out += "\\n"; break;
			case '\r': out += "\\r"; break;
			case '\t': out += "\\t"; break;
			default:
				if (c < 0x20)
				{
					char buf[8];
					std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
					out += buf;
				}
				else
				{
					out.push_back(static_cast<char>(c));
				}
				break;
			}
		}
		return out;
	}

	inline void AppendUtf8(std::string& out, uint32_t cp)
	{
		if (cp <= 0x7Fu)
		{
			out.push_back(static_cast<char>(cp));
		}
		else if (cp <= 0x7FFu)
		{
			out.push_back(static_cast<char>(0xC0u | ((cp >> 6) & 0x1Fu)));
			out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
		}
		else if (cp <= 0xFFFFu)
		{
			out.push_back(static_cast<char>(0xE0u | ((cp >> 12) & 0x0Fu)));
			out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
			out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
		}
		else if (cp <= 0x10FFFFu)
		{
			out.push_back(static_cast<char>(0xF0u | ((cp >> 18) & 0x07u)));
			out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
			out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
			out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
		}
	}

	inline std::string Serialize(Value const& v)
	{
		switch (v.type)
		{
		case Type::Null:
			return "null";
		case Type::Bool:
			return v.boolVal ? "true" : "false";
		case Type::Int64:
			return std::to_string(v.intVal);
		case Type::Double:
		{
			if (!std::isfinite(v.doubleVal)) return "null";
			std::ostringstream oss;
			oss << std::setprecision(15) << v.doubleVal;
			std::string s = oss.str();
			if (s.find('.') == std::string::npos && s.find('e') == std::string::npos && s.find('E') == std::string::npos)
			{
				s += ".0";
			}
			return s;
		}
		case Type::String:
			return "\"" + EscapeString(v.strVal) + "\"";
		case Type::Array:
		{
			std::string out = "[";
			for (size_t i = 0; i < v.arrVal.size(); ++i)
			{
				if (i > 0) out.push_back(',');
				out += Serialize(v.arrVal[i]);
			}
			out.push_back(']');
			return out;
		}
		case Type::Object:
		{
			std::string out = "{";
			bool first = true;
			for (auto const& kv : v.objVal)
			{
				if (!first) out.push_back(',');
				first = false;
				out.push_back('"');
				out += EscapeString(kv.first);
				out += "\":";
				out += Serialize(kv.second);
			}
			out.push_back('}');
			return out;
		}
		}
		return "null";
	}

	class Parser
	{
	public:
		explicit Parser(std::string const& text) : m_text(text) {}

		bool Parse(Value& out, std::string& err)
		{
			SkipWs();
			if (!ParseValue(out, err, 0)) return false;
			SkipWs();
			if (m_pos != m_text.size())
			{
				err = "Unexpected trailing characters in JSON";
				return false;
			}
			return true;
		}

	private:
		static constexpr int kMaxDepth = 64;
		std::string const& m_text;
		size_t m_pos = 0;

		void SkipWs()
		{
			while (m_pos < m_text.size())
			{
				char c = m_text[m_pos];
				if (c == ' ' || c == '\t' || c == '\r' || c == '\n') ++m_pos;
				else break;
			}
		}

		bool ParseHex4(uint32_t& out)
		{
			if (m_pos + 4 > m_text.size()) return false;
			uint32_t val = 0;
			for (int i = 0; i < 4; ++i)
			{
				char c = m_text[m_pos++];
				val <<= 4;
				if (c >= '0' && c <= '9') val |= static_cast<uint32_t>(c - '0');
				else if (c >= 'a' && c <= 'f') val |= static_cast<uint32_t>(c - 'a' + 10);
				else if (c >= 'A' && c <= 'F') val |= static_cast<uint32_t>(c - 'A' + 10);
				else return false;
			}
			out = val;
			return true;
		}

		bool ParseString(std::string& out, std::string& err)
		{
			if (m_pos >= m_text.size() || m_text[m_pos] != '"')
			{
				err = "Expected '\"'";
				return false;
			}
			++m_pos;
			out.clear();
			while (m_pos < m_text.size())
			{
				unsigned char c = static_cast<unsigned char>(m_text[m_pos++]);
				if (c == '"') return true;
				if (c < 0x20)
				{
					err = "Unescaped control character in JSON string";
					return false;
				}
				if (c != '\\')
				{
					out.push_back(static_cast<char>(c));
					continue;
				}
				if (m_pos >= m_text.size())
				{
					err = "Unterminated escape in JSON string";
					return false;
				}
				char e = m_text[m_pos++];
				switch (e)
				{
				case '"': out.push_back('"'); break;
				case '\\': out.push_back('\\'); break;
				case '/': out.push_back('/'); break;
				case 'b': out.push_back('\b'); break;
				case 'f': out.push_back('\f'); break;
				case 'n': out.push_back('\n'); break;
				case 'r': out.push_back('\r'); break;
				case 't': out.push_back('\t'); break;
				case 'u':
				{
					uint32_t cp = 0;
					if (!ParseHex4(cp))
					{
						err = "Invalid \\u escape";
						return false;
					}
					if (cp >= 0xDC00u && cp <= 0xDFFFu)
					{
						err = "Unpaired UTF-16 low surrogate";
						return false;
					}
					if (cp >= 0xD800u && cp <= 0xDBFFu)
					{
						if (m_pos + 2 > m_text.size() || m_text[m_pos] != '\\' || m_text[m_pos + 1] != 'u')
						{
							err = "Unpaired UTF-16 high surrogate";
							return false;
						}
						m_pos += 2;
						uint32_t low = 0;
						if (!ParseHex4(low) || low < 0xDC00u || low > 0xDFFFu)
						{
							err = "Invalid surrogate pair";
							return false;
						}
						cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
					}
					AppendUtf8(out, cp);
					break;
				}
				default:
					err = "Invalid escape sequence";
					return false;
				}
			}
			err = "Unterminated JSON string";
			return false;
		}

		bool ParseNumber(Value& out, std::string& err)
		{
			size_t start = m_pos;
			if (m_pos < m_text.size() && m_text[m_pos] == '-') ++m_pos;
			if (m_pos >= m_text.size())
			{
				err = "Invalid number";
				return false;
			}
			if (m_text[m_pos] == '0')
			{
				++m_pos;
			}
			else if (m_text[m_pos] >= '1' && m_text[m_pos] <= '9')
			{
				while (m_pos < m_text.size() && m_text[m_pos] >= '0' && m_text[m_pos] <= '9') ++m_pos;
			}
			else
			{
				err = "Invalid number";
				return false;
			}
			bool isFloat = false;
			if (m_pos < m_text.size() && m_text[m_pos] == '.')
			{
				isFloat = true;
				++m_pos;
				if (m_pos >= m_text.size() || m_text[m_pos] < '0' || m_text[m_pos] > '9')
				{
					err = "Invalid fractional number";
					return false;
				}
				while (m_pos < m_text.size() && m_text[m_pos] >= '0' && m_text[m_pos] <= '9') ++m_pos;
			}
			if (m_pos < m_text.size() && (m_text[m_pos] == 'e' || m_text[m_pos] == 'E'))
			{
				isFloat = true;
				++m_pos;
				if (m_pos < m_text.size() && (m_text[m_pos] == '+' || m_text[m_pos] == '-')) ++m_pos;
				if (m_pos >= m_text.size() || m_text[m_pos] < '0' || m_text[m_pos] > '9')
				{
					err = "Invalid exponent";
					return false;
				}
				while (m_pos < m_text.size() && m_text[m_pos] >= '0' && m_text[m_pos] <= '9') ++m_pos;
			}
			std::string numStr = m_text.substr(start, m_pos - start);
			char* endPtr = nullptr;
			if (!isFloat)
			{
				errno = 0;
				long long iv = std::strtoll(numStr.c_str(), &endPtr, 10);
				if (errno == 0 && endPtr == numStr.c_str() + numStr.size())
				{
					out = Value::Int(static_cast<int64_t>(iv));
					return true;
				}
			}
			errno = 0;
			double dv = std::strtod(numStr.c_str(), &endPtr);
			if (errno != 0 || endPtr != numStr.c_str() + numStr.size() || !std::isfinite(dv))
			{
				err = "Number out of range";
				return false;
			}
			out = Value::Double(dv);
			return true;
		}

		bool ParseValue(Value& out, std::string& err, int depth)
		{
			if (depth > kMaxDepth)
			{
				err = "JSON nesting depth exceeded";
				return false;
			}
			SkipWs();
			if (m_pos >= m_text.size())
			{
				err = "Unexpected end of JSON";
				return false;
			}
			char c = m_text[m_pos];
			if (c == 'n' && m_text.compare(m_pos, 4, "null") == 0)
			{
				m_pos += 4;
				out = Value::Null();
				return true;
			}
			if (c == 't' && m_text.compare(m_pos, 4, "true") == 0)
			{
				m_pos += 4;
				out = Value::Bool(true);
				return true;
			}
			if (c == 'f' && m_text.compare(m_pos, 5, "false") == 0)
			{
				m_pos += 5;
				out = Value::Bool(false);
				return true;
			}
			if (c == '"')
			{
				std::string s;
				if (!ParseString(s, err)) return false;
				out = Value::String(std::move(s));
				return true;
			}
			if (c == '-' || (c >= '0' && c <= '9'))
			{
				return ParseNumber(out, err);
			}
			if (c == '[')
			{
				++m_pos;
				out = Value::Array();
				SkipWs();
				if (m_pos < m_text.size() && m_text[m_pos] == ']')
				{
					++m_pos;
					return true;
				}
				while (true)
				{
					Value elem;
					if (!ParseValue(elem, err, depth + 1)) return false;
					out.arrVal.push_back(std::move(elem));
					SkipWs();
					if (m_pos >= m_text.size()) { err = "Unterminated array"; return false; }
					if (m_text[m_pos] == ']') { ++m_pos; return true; }
					if (m_text[m_pos] != ',') { err = "Expected ',' or ']' in array"; return false; }
					++m_pos;
				}
			}
			if (c == '{')
			{
				++m_pos;
				out = Value::Object();
				SkipWs();
				if (m_pos < m_text.size() && m_text[m_pos] == '}')
				{
					++m_pos;
					return true;
				}
				while (true)
				{
					SkipWs();
					std::string key;
					if (!ParseString(key, err)) return false;
					SkipWs();
					if (m_pos >= m_text.size() || m_text[m_pos] != ':')
					{
						err = "Expected ':' after object key";
						return false;
					}
					++m_pos;
					Value val;
					if (!ParseValue(val, err, depth + 1)) return false;
					out.objVal[std::move(key)] = std::move(val);
					SkipWs();
					if (m_pos >= m_text.size()) { err = "Unterminated object"; return false; }
					if (m_text[m_pos] == '}') { ++m_pos; return true; }
					if (m_text[m_pos] != ',') { err = "Expected ',' or '}' in object"; return false; }
					++m_pos;
				}
			}
			err = "Unexpected token in JSON";
			return false;
		}
	};

	inline bool Parse(std::string const& text, Value& out, std::string& err)
	{
		Parser p(text);
		return p.Parse(out, err);
	}
}
