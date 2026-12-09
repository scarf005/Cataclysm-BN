//! Formats Cataclysm: Bright Nights `.json` data files byte for byte like `tools/format/json_formatter`.
//!
//! The layout rules come from `JsonOut` in `src/json.cpp` and `format()` in `tools/format/format.cpp`:
//! - The top-level value and its direct children always wrap.
//! - Deeper arrays and objects stay on one line when that line is at most 120 bytes long.
//! - `"rows"` and `"blueprint"` arrays with more than one element always wrap.
//! - Strings keep their escapes. Member names and numbers are written again from their values.

#[cfg(feature = "wasm")]
mod wasm_plugin;

/// The longest one-line array or object, in bytes, counting the separator before it.
const MAX_LINE: usize = 120;

enum Value<'a> {
    Object(Vec<(Vec<u8>, Value<'a>)>),
    Array(Vec<Value<'a>>),
    /// A string token with its quotes and escapes, as written.
    String(&'a [u8]),
    /// A number already written in the output form.
    Number(Vec<u8>),
    /// `true`, `false` or `null`.
    Literal(&'a [u8]),
}

/// Returns `text` formatted, or an error with the line and column of the first syntax error.
pub fn format_bytes(text: &[u8]) -> Result<Vec<u8>, String> {
    let mut parser = Parser { text, pos: 0 };
    let value = parser.value()?;
    parser.skip_whitespace()?;
    if parser.pos != text.len() {
        return Err(parser.error("expected the end of the file"));
    }
    let mut formatter = Formatter {
        out: Vec::with_capacity(text.len()),
        indent: 0,
        depth: -1,
        need_separator: false,
        need_wrap: Vec::new(),
    };
    formatter.format(&value, false);
    formatter.out.push(b'\n');
    Ok(formatter.out)
}

struct Parser<'a> {
    text: &'a [u8],
    pos: usize,
}

impl<'a> Parser<'a> {
    fn error(&self, message: &str) -> String {
        let before = &self.text[..self.pos.min(self.text.len())];
        let line_start = before
            .iter()
            .rposition(|&c| c == b'\n')
            .map_or(0, |i| i + 1);
        let line = before.iter().filter(|&&c| c == b'\n').count() + 1;
        format!("{line}:{}: {message}", before.len() - line_start + 1)
    }

    fn peek(&self) -> Option<u8> {
        self.text.get(self.pos).copied()
    }

    fn skip_whitespace(&mut self) -> Result<(), String> {
        while let Some(c) = self.peek() {
            match c {
                b' ' | b'\n' | b'\t' | b'\r' => self.pos += 1,
                b'/' => {
                    return Err(self.error(
                        "comments are not allowed in .json files, rename the file to .jsonc",
                    ));
                }
                _ => break,
            }
        }
        Ok(())
    }

    /// Skips whitespace, then consumes `close` and returns true when it comes next.
    fn at_end(&mut self, close: u8) -> Result<bool, String> {
        self.skip_whitespace()?;
        if self.peek() == Some(close) {
            self.pos += 1;
            return Ok(true);
        }
        Ok(false)
    }

    fn separator(&mut self, close: u8) -> Result<bool, String> {
        self.skip_whitespace()?;
        match self.peek() {
            Some(b',') => {
                self.pos += 1;
                self.at_end(close)
            }
            Some(c) if c == close => {
                self.pos += 1;
                Ok(true)
            }
            _ => Err(self.error(&format!("expected ',' or '{}'", close as char))),
        }
    }

    fn value(&mut self) -> Result<Value<'a>, String> {
        self.skip_whitespace()?;
        match self.peek() {
            Some(b'{') => self.object(),
            Some(b'[') => self.array(),
            Some(b'"') => Ok(Value::String(self.string()?)),
            Some(b'-' | b'0'..=b'9') => {
                let start = self.pos;
                while matches!(
                    self.peek(),
                    Some(b'+' | b'-' | b'.' | b'e' | b'E' | b'0'..=b'9')
                ) {
                    self.pos += 1;
                }
                let number = format_number(&self.text[start..self.pos]);
                number
                    .map(Value::Number)
                    .ok_or_else(|| self.error("invalid number"))
            }
            _ => {
                let rest = &self.text[self.pos..];
                let literal = [&b"true"[..], b"false", b"null"]
                    .into_iter()
                    .find(|word| rest.starts_with(word));
                let literal = literal.ok_or_else(|| self.error("expected a value"))?;
                self.pos += literal.len();
                Ok(Value::Literal(literal))
            }
        }
    }

    fn array(&mut self) -> Result<Value<'a>, String> {
        self.pos += 1;
        let mut items = Vec::new();
        if !self.at_end(b']')? {
            loop {
                items.push(self.value()?);
                if self.separator(b']')? {
                    break;
                }
            }
        }
        Ok(Value::Array(items))
    }

    fn object(&mut self) -> Result<Value<'a>, String> {
        self.pos += 1;
        let mut members = Vec::new();
        if !self.at_end(b'}')? {
            loop {
                if self.peek() != Some(b'"') {
                    return Err(self.error("expected a member name"));
                }
                let name = unescape(self.string()?);
                self.skip_whitespace()?;
                if self.peek() != Some(b':') {
                    return Err(self.error("expected ':'"));
                }
                self.pos += 1;
                members.push((name, self.value()?));
                if self.separator(b'}')? {
                    break;
                }
            }
        }
        Ok(Value::Object(members))
    }

    /// Returns the string token at the cursor, with its quotes.
    fn string(&mut self) -> Result<&'a [u8], String> {
        let start = self.pos;
        self.pos += 1;
        loop {
            match self.peek() {
                Some(b'"') => break,
                Some(b'\\') => self.pos += 2,
                Some(c) if c >= 0x20 => self.pos += 1,
                _ => return Err(self.error("unterminated string")),
            }
        }
        self.pos += 1;
        Ok(&self.text[start..self.pos])
    }
}

/// Decodes the escapes of a string token, without its quotes, like `JsonIn::get_string`.
fn unescape(token: &[u8]) -> Vec<u8> {
    let mut out = Vec::with_capacity(token.len());
    let mut bytes = token[1..token.len() - 1].iter().copied();
    while let Some(c) = bytes.next() {
        if c != b'\\' {
            out.push(c);
            continue;
        }
        match bytes.next() {
            Some(b'b') => out.push(0x08),
            Some(b'f') => out.push(0x0c),
            Some(b'n') => out.push(b'\n'),
            Some(b'r') => out.push(b'\r'),
            Some(b't') => out.push(b'\t'),
            Some(b'u') => {
                let hex: Vec<u8> = bytes.by_ref().take(4).collect();
                let code = std::str::from_utf8(&hex)
                    .ok()
                    .and_then(|hex| u32::from_str_radix(hex, 16).ok());
                let c = code
                    .and_then(char::from_u32)
                    .unwrap_or(char::REPLACEMENT_CHARACTER);
                out.extend_from_slice(c.encode_utf8(&mut [0; 4]).as_bytes());
            }
            Some(c) => out.push(c),
            None => {}
        }
    }
    out
}

/// Writes a number like `format()` in `tools/format/format.cpp`.
///
/// A number without `.` is an integer, scaled by its exponent like `JsonIn::get_any_int`.
/// A number with `.` is a double, printed with `std::to_string` and stripped of trailing zeros.
fn format_number(raw: &[u8]) -> Option<Vec<u8>> {
    let text = std::str::from_utf8(raw).ok()?;
    let (negative, unsigned) = text
        .strip_prefix('-')
        .map_or((false, text), |rest| (true, rest));
    let (mantissa, exponent) = match unsigned.split_once(['e', 'E']) {
        Some((mantissa, exponent)) => (mantissa, exponent.parse::<i32>().ok()?),
        None => (unsigned, 0),
    };
    let (int_digits, fract_digits) = mantissa.split_once('.').unwrap_or((mantissa, ""));
    if int_digits.is_empty()
        || !int_digits
            .bytes()
            .chain(fract_digits.bytes())
            .all(|c| c.is_ascii_digit())
    {
        return None;
    }
    let integral = int_digits.parse::<u64>().ok()?;
    if !mantissa.contains('.') {
        // get_any_int multiplies by 10 twice for each step of a positive exponent.
        let scaled = match exponent {
            ..0 => {
                integral
                    / 10u64
                        .checked_pow(exponent.unsigned_abs())
                        .unwrap_or(u64::MAX)
            }
            _ => integral.checked_mul(100u64.checked_pow(exponent as u32)?)?,
        };
        let sign = if negative && scaled != 0 { "-" } else { "" };
        return Some(format!("{sign}{scaled}").into_bytes());
    }
    let fract = if fract_digits.is_empty() {
        0
    } else {
        fract_digits.parse::<u64>().ok()?
    };
    let fract_exp = exponent - fract_digits.len() as i32;
    let sum = fract as f64 * 10f64.powi(fract_exp) + integral as f64 * 10f64.powi(exponent);
    let mut out = format!("{:.6}", if negative { -sum } else { sum });
    out.truncate(out.trim_end_matches('0').len());
    if out.ends_with('.') {
        out.push('0');
    }
    Some(out.into_bytes())
}

/// The output state of `JsonOut` with pretty printing on.
struct Formatter {
    out: Vec<u8>,
    indent: usize,
    depth: i32,
    need_separator: bool,
    need_wrap: Vec<bool>,
}

impl Formatter {
    /// True when `indent` is below `level`, or when the innermost array or object wraps.
    fn wraps_at(&self, level: usize) -> bool {
        self.indent < level || self.need_wrap.last() == Some(&true)
    }

    fn break_or_space(&mut self, level: usize) {
        if self.wraps_at(level) {
            self.out.push(b'\n');
            self.out.resize(self.out.len() + self.indent * 2, b' ');
        } else {
            self.out.push(b' ');
        }
    }

    fn write_separator(&mut self) {
        if self.need_separator {
            self.out.push(b',');
            self.break_or_space(2);
            self.need_separator = false;
        }
    }

    fn start(&mut self, open: u8, wrap: bool) {
        self.write_separator();
        self.out.push(open);
        self.need_wrap.push(wrap);
        self.indent += 1;
        self.break_or_space(2);
    }

    fn end(&mut self, close: u8) {
        self.indent -= 1;
        self.break_or_space(1);
        self.need_wrap.pop();
        self.out.push(close);
        self.need_separator = true;
    }

    fn scalar(&mut self, text: &[u8]) {
        self.write_separator();
        self.out.extend_from_slice(text);
        self.need_separator = true;
    }

    /// Writes a member name like `JsonOut::member`.
    fn member(&mut self, name: &[u8]) {
        self.write_separator();
        self.out.push(b'"');
        for &c in name {
            match c {
                b'"' => self.out.extend_from_slice(b"\\\""),
                b'\\' => self.out.extend_from_slice(b"\\\\"),
                0x08 => self.out.extend_from_slice(b"\\b"),
                0x0c => self.out.extend_from_slice(b"\\f"),
                b'\n' => self.out.extend_from_slice(b"\\n"),
                b'\r' => self.out.extend_from_slice(b"\\r"),
                b'\t' => self.out.extend_from_slice(b"\\t"),
                ..0x20 => self.out.extend_from_slice(format!("\\u{c:04X}").as_bytes()),
                _ => self.out.push(c),
            }
        }
        self.out.extend_from_slice(b"\": ");
    }

    fn format(&mut self, value: &Value, force_wrap: bool) {
        self.depth += 1;
        match value {
            Value::Object(_) | Value::Array(_) => self.collection(value, force_wrap),
            Value::String(text) | Value::Literal(text) => self.scalar(text),
            Value::Number(text) => self.scalar(text),
        }
        self.depth -= 1;
    }

    /// Writes an array or object on one line, and again wrapped when that line is too long.
    fn collection(&mut self, value: &Value, force_wrap: bool) {
        if self.depth > 1 && !force_wrap {
            let start = self.out.len();
            let need_separator = self.need_separator;
            self.write_collection(value, false);
            if self.out.len() - start <= MAX_LINE {
                return;
            }
            self.out.truncate(start);
            self.need_separator = need_separator;
        }
        self.write_collection(value, true);
    }

    fn write_collection(&mut self, value: &Value, wrap: bool) {
        match value {
            Value::Array(items) => {
                self.start(b'[', wrap);
                items.iter().for_each(|item| self.format(item, false));
                self.end(b']');
            }
            Value::Object(members) => {
                self.start(b'{', wrap);
                for (name, item) in members {
                    self.member(name);
                    let grid = matches!(&name[..], b"rows" | b"blueprint")
                        && matches!(item, Value::Array(rows) if rows.len() > 1);
                    self.format(item, grid);
                }
                self.end(b'}');
            }
            _ => unreachable!("write_collection takes an array or an object"),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::format_bytes;

    fn format(text: &str) -> String {
        String::from_utf8(format_bytes(text.as_bytes()).unwrap()).unwrap()
    }

    /// The top level and its children wrap, short nested values stay on one line, and an empty
    /// collection gets two spaces, like `[  ]` from json_formatter.
    #[test]
    fn wraps_top_levels_and_keeps_short_values_inline() {
        let text = r#"[{"id":"a","xs":[1,2],"o":{"k":[]},"e":{}}]"#;
        let expected = "[\n  {\n    \"id\": \"a\",\n    \"xs\": [ 1, 2 ],\n    \"o\": { \"k\": [  ] },\n    \"e\": {  }\n  }\n]\n";
        assert_eq!(format(text), expected);
    }

    /// A nested array of 25 five-letter strings is longer than 120 bytes on one line, so it wraps.
    #[test]
    fn wraps_long_nested_values() {
        let items = vec!["\"abcde\""; 25].join(",");
        let formatted = format(&format!(r#"[{{"xs":[{items}]}}]"#));
        assert!(
            formatted.contains("\"xs\": [\n      \"abcde\",\n"),
            "{formatted}"
        );
    }

    /// A 2x2 "rows" grid wraps although it is short, and its object stays on one line around it.
    /// The expected text is the output of json_formatter for the same input.
    #[test]
    fn wraps_rows_with_more_than_one_row() {
        let formatted = format(r#"[{"object":{"rows":[". ",". "],"x":1}}]"#);
        assert_eq!(
            formatted,
            "[\n  {\n    \"object\": { \"rows\": [\n        \". \",\n        \". \"\n      ], \"x\": 1 }\n  }\n]\n"
        );
    }

    /// Doubles print with six decimals and lose trailing zeros, integers lose `-` on zero, and
    /// string escapes stay as written.
    #[test]
    fn rewrites_numbers_and_keeps_strings() {
        assert_eq!(
            format(r#"[1.50,0.1234567,-0,2.0,"a\/b"]"#),
            "[\n  1.5,\n  0.123457,\n  0,\n  2.0,\n  \"a\\/b\"\n]\n"
        );
    }

    /// Trailing commas are dropped, and a comment is an error that points to .jsonc.
    #[test]
    fn drops_trailing_commas_and_rejects_comments() {
        assert_eq!(format("[1,]"), "[\n  1\n]\n");
        let error = format_bytes(b"[\n  1 // x\n]").unwrap_err();
        assert!(
            error.starts_with("2:5: comments are not allowed"),
            "{error}"
        );
    }
}
