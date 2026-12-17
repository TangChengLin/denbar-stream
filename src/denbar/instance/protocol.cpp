/**
 * @file src/denbar/instance/protocol.cpp
 * @brief Strict instance v1 codec, ULIDs and heartbeat cadence.
 */
// local includes
#include "protocol.h"

// standard includes
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <set>

// lib includes
#include <openssl/rand.h>

namespace denbar::instance {
  namespace {
    constexpr std::string_view alphabet = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";  ///< Crockford Base32.

    /** @brief Reject malformed input without reflecting its contents in exceptions or logs. */
    void require(bool valid) {
      if (!valid) {
        throw std::invalid_argument("invalid instance protocol data");
      }
    }

    /** @brief Restrict wire timestamps to the nonnegative signed Java long range. */
    bool timestamp(const json &value) {
      return value.is_number_integer() && value >= 0 && value <= INT64_MAX && (!value.is_number_unsigned() || value.get<std::uint64_t>() <= INT64_MAX);
    }

    /** @brief Validate a nonempty signed URL without recording it or making a request. */
    bool url(const std::string &value) {
      const auto prefix = value.starts_with("https://") ? 8u : value.starts_with("http://") ? 7u :
                                                                                              0u;
      return prefix && value.size() > prefix && std::ranges::none_of(value, [](unsigned char c) {
               return c <= 32 || c == 127;
             });
    }
  }  // namespace

  std::int64_t utc_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
  }

  bool ulid(std::string_view id) {
    return id.size() == 26 && id.front() <= '7' && id.find_first_not_of(alphabet) == std::string_view::npos;
  }

  std::string new_id() {
    std::array<unsigned char, 10> random {};
    if (RAND_bytes(random.data(), random.size()) != 1) {
      throw std::runtime_error("message entropy unavailable");
    }
    std::string result(26, '0');
    auto now = utc_ms();
    for (int i = 9; i >= 0; --i, now >>= 5) {
      result[i] = alphabet[now & 31];
    }
    for (int bit = 0; bit < 80; ++bit) {
      const auto index = 10 + bit / 5;
      if (bit % 5 == 0) {
        result[index] = 0;
      }
      result[index] = static_cast<char>(result[index] * 2 + ((random[bit / 8] >> (7 - bit % 8)) & 1));
      if (bit % 5 == 4) {
        result[index] = alphabet[static_cast<unsigned char>(result[index])];
      }
    }
    return result;
  }

  json decode(std::string_view text) {
    require(!text.empty() && text.size() <= 65536);
    std::vector<std::set<std::string>> keys;
    return json::parse(text, [&](int depth, json::parse_event_t event, json &value) {
      require(depth <= 64);
      if (event == json::parse_event_t::object_start) {
        keys.emplace_back();
      } else if (event == json::parse_event_t::key) {
        require(keys.back().insert(value.get<std::string>()).second);
      } else if (event == json::parse_event_t::object_end) {
        keys.pop_back();
      }
      return true;
    });
  }

  bool unicast(std::string_view value) {
    for (int i = 0; i < 4; ++i) {
      const auto pos = value.find('.');
      const auto part = value.substr(0, pos);
      unsigned number {};
      const auto [end, error] = std::from_chars(part.data(), part.data() + part.size(), number);
      if ((pos == value.npos) != (i == 3) || error != std::errc {} || end != part.data() + part.size() || (part.size() > 1 && part.front() == '0') || number > 255 || (i == 0 && (!number || number >= 224))) {
        return false;
      }
      if (i < 3) {
        value.remove_prefix(pos + 1);
      }
    }
    return true;
  }

  std::string fingerprint(std::string value) {
    if (value.size() != 64 || value.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) {
      return {};
    }
    for (auto &c : value) {
      if (c >= 'a' && c <= 'f') {
        c -= 'a' - 'A';
      }
    }
    return value;
  }

  std::pair<std::string, std::string> gateway(const json &role) {
    auto url = role.at("gateway").at("instanceUrl").get<std::string>();
    constexpr std::string_view scheme = "wss://";
    constexpr std::string_view path = "/ws/instance";
    require(url.starts_with(scheme) && url.ends_with(path));
    auto authority = url.substr(scheme.size(), url.size() - scheme.size() - path.size());
    const auto split = authority.find(':');
    const auto host = authority.substr(0, split);
    const auto port = split == authority.npos ? "443" : authority.substr(split + 1);
    require(!host.empty() && host.size() <= 253 && host.find_first_not_of("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ.-") == host.npos);
    require(host.front() != '.' && host.back() != '.' && !host.contains(".."));
    require(!port.empty() && port.size() <= 5 && port.find_first_not_of("0123456789") == port.npos && port.front() != '0' && std::stoi(port) <= 65535);
    return {host, port};
  }

  json inbound(std::string_view text) {
    auto message = decode(text);
    require(message.at("v").is_number_integer() && message.at("v") == 1 && ulid(message.at("id").get<std::string>()) && timestamp(message.at("ts")));
    const auto kind = message.at("type").get<std::string>();
    auto &payload = message.at("payload");
    if (kind == "hello.result" || kind == "ping.result") {
      const auto &code = message.at("code");
      require(ulid(message.at("re").get<std::string>()) && code.is_number_integer() && message.at("msg").is_string());
      require(code == 0 ? payload.is_object() : code >= 1000 && code <= 8999 && payload.is_null());
      return message;
    }
    require(!message.contains("re") && !message.contains("code") && !message.contains("msg"));
    require(ulid(payload.at("commandId").get<std::string>()));
    json known {{"commandId", payload.at("commandId")}};
    if (kind == "cmd.prepare" || kind == "cmd.recycle") {
      require(ulid(payload.at("sessionId").get<std::string>()));
      known["sessionId"] = payload.at("sessionId");
      if (kind == "cmd.prepare") {
        const auto pin = payload.at("pin").get<std::string>();
        require(pin.size() == 4 && pin.find_first_not_of("0123456789") == pin.npos);
        require(payload.at("gameId").get<std::string>().find_first_not_of(" \r\n\t") != std::string::npos);
        known["gameId"] = payload.at("gameId");
        known["pin"] = pin;
        if (!payload["downloadUrl"].is_null()) {
          require(url(payload.at("downloadUrl").get<std::string>()));
          known["downloadUrl"] = payload.at("downloadUrl");
        }
        if (!payload["incrementalDownloadUrls"].is_null()) {
          const auto &urls = payload.at("incrementalDownloadUrls");
          require(urls.is_array());
          for (const auto &item : urls) {
            require(url(item.get<std::string>()));
          }
          known["incrementalDownloadUrls"] = urls;
        }
      } else {
        if (!payload["uploadUrl"].is_null()) {
          require(url(payload.at("uploadUrl").get<std::string>()));
          known["uploadUrl"] = payload.at("uploadUrl");
        }
        if (!payload["uploadId"].is_null() || !payload["expiresAt"].is_null()) {
          require(known.contains("uploadUrl") && ulid(payload.at("uploadId").get<std::string>()) && timestamp(payload.at("expiresAt")));
          known["uploadId"] = payload.at("uploadId");
          known["expiresAt"] = payload.at("expiresAt");
        }
      }
    } else if (kind == "cmd.maintain") {
      require(payload.at("enabled").is_boolean());
      known["enabled"] = payload.at("enabled");
    } else if (kind == "cmd.content") {
      require(!payload.at("taskId").get<std::string>().empty());
      known["taskId"] = payload.at("taskId");
    } else {
      require(kind == "cmd.restore" || kind == "cmd.reboot");
    }
    payload = std::move(known);
    return message;
  }

  json envelope(const std::string &type, const json &payload) {
    return {{"v", 1}, {"id", new_id()}, {"type", type}, {"ts", utc_ms()}, {"payload", payload}};
  }

  json channel_t::hello(json inventory, const std::string &last_completed) {
    if (!last_completed.empty()) {
      require(ulid(last_completed));
      inventory["lastCompletedCommandId"] = last_completed;
    }
    auto frame = envelope("hello", inventory);
    greeting_ = frame.at("id");
    return frame;
  }

  void channel_t::reply(const json &message) {
    const auto ref = message.at("re").get<std::string>();
    if (!ready_ && message.at("type") == "hello.result" && ref == greeting_) {
      require(message.at("code") == 0);
      ready_ = true;
    } else if (ready_ && message.at("type") == "ping.result") {
      const auto found = std::ranges::find(pending_, ref);
      if (found != pending_.end()) {
        require(message.at("code") == 0);
        pending_.erase(pending_.begin(), std::next(found));
      }
    }
  }

  bool channel_t::ready() const {
    return ready_;
  }

  std::vector<json> channel_t::tick(std::int64_t elapsed_ms, const json &health) {
    std::vector<json> frames;
    if (!ready_) {
      require(elapsed_ms < 5000);
      return frames;
    }
    if (elapsed_ms >= ping_at_) {
      require(pending_.size() < 60);
      auto &ping = frames.emplace_back(envelope("ping", json::object()));
      pending_.push_back(ping.at("id"));
      ping_at_ = elapsed_ms + 1000;
    }
    if (health.is_object() && (health != previous_ || elapsed_ms >= health_at_)) {
      frames.emplace_back(envelope("health", health));
      health_at_ = elapsed_ms + 5000;
    }
    previous_ = health;
    return frames;
  }
}  // namespace denbar::instance
