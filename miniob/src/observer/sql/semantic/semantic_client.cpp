#include "sql/semantic/semantic_client.h"

#include <arpa/inet.h>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <memory>
#include <netinet/in.h>
#include <poll.h>
#include <string_view>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>

#include "common/log/log.h"
#include "json/json.h"

namespace {

using Clock = std::chrono::steady_clock;

constexpr int DEFAULT_PORT = 37891;
constexpr int DEFAULT_TIMEOUT_MS = 20000;
constexpr size_t MAX_RESPONSE_BYTES = 16 * 1024;
constexpr uint64_t MAX_JSON_INTEGER = (uint64_t{1} << 53) - 1;

class Socket
{
public:
  Socket() : fd_(socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0)) {}
  ~Socket()
  {
    if (fd_ >= 0) {
      close(fd_);
    }
  }
  Socket(const Socket &) = delete;
  Socket &operator=(const Socket &) = delete;

  int fd() const { return fd_; }

private:
  int fd_;
};

template <typename Integer>
bool parse_integer(std::string_view text, Integer &value)
{
  if (text.empty()) {
    return false;
  }
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
  return error == std::errc{} && end == text.data() + text.size();
}

bool get_integer_config(const char *name, int fallback, int min, int max, int &value)
{
  const char *configured = std::getenv(name);
  value                  = fallback;
  return !configured || (parse_integer(configured, value) && value >= min && value <= max);
}

bool wait_socket(int fd, short events, Clock::time_point deadline)
{
  for (auto now = Clock::now(); now < deadline; now = Clock::now()) {
    const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(deadline - now);
    pollfd     pending{fd, events, 0};
    const int  ready = poll(&pending, 1, static_cast<int>(remaining.count()));
    if (ready < 0 && errno == EINTR) {
      continue;
    }
    return ready > 0 && (pending.revents & (events | POLLERR | POLLHUP)) != 0;
  }
  return false;
}

bool connect_loopback(int fd, int port, Clock::time_point deadline)
{
  sockaddr_in address{};
  address.sin_family      = AF_INET;
  address.sin_port        = htons(port);
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (connect(fd, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) == 0) {
    return true;
  }
  if ((errno != EINPROGRESS && errno != EINTR) || !wait_socket(fd, POLLOUT, deadline)) {
    return false;
  }
  int       error = 0;
  socklen_t size  = sizeof(error);
  return getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &size) == 0 && error == 0;
}

bool retryable_socket_error()
{
  return errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK;
}

bool send_request(int fd, std::string_view request, Clock::time_point deadline)
{
  while (!request.empty() && wait_socket(fd, POLLOUT, deadline)) {
    const ssize_t written = send(fd, request.data(), request.size(), MSG_NOSIGNAL);
    if (written > 0) {
      request.remove_prefix(written);
    } else if (written == 0 || !retryable_socket_error()) {
      return false;
    }
  }
  return request.empty();
}

bool receive_response(int fd, std::string &response, Clock::time_point deadline)
{
  char buffer[4096];
  while (wait_socket(fd, POLLIN, deadline)) {
    const ssize_t received = recv(fd, buffer, sizeof(buffer), 0);
    if (received == 0) {
      return !response.empty();
    }
    if (received < 0) {
      if (retryable_socket_error()) {
        continue;
      }
      return false;
    }
    if (response.size() + received > MAX_RESPONSE_BYTES) {
      return false;
    }
    response.append(buffer, received);
  }
  return false;
}

std::string_view trim_header(std::string_view value)
{
  const size_t first = value.find_first_not_of(" \t");
  return first == std::string_view::npos ? std::string_view{} : value.substr(first, value.find_last_not_of(" \t") - first + 1);
}

std::string lower_ascii(std::string_view text)
{
  std::string lower(text);
  for (char &character : lower) {
    if (character >= 'A' && character <= 'Z') {
      character += 'a' - 'A';
    }
  }
  return lower;
}

bool parse_http_response(std::string_view response, int &status, std::string_view &body)
{
  const size_t status_end = response.find("\r\n");
  if (status_end == std::string_view::npos) {
    return false;
  }
  const std::string_view status_line = response.substr(0, status_end);
  if ((!status_line.starts_with("HTTP/1.1 ") && !status_line.starts_with("HTTP/1.0 ")) || status_line.size() < 12 ||
      (status_line.size() > 12 && status_line[12] != ' ') || !parse_integer(status_line.substr(9, 3), status) ||
      status < 100 || status > 599) {
    return false;
  }
  response.remove_prefix(status_end + 2);

  size_t content_length = 0;
  bool   has_length     = false;
  bool   has_json       = false;
  while (!response.starts_with("\r\n")) {
    const size_t line_end = response.find("\r\n");
    if (line_end == std::string_view::npos) {
      return false;
    }
    const std::string_view header = response.substr(0, line_end);
    response.remove_prefix(line_end + 2);
    const size_t colon = header.find(':');
    if (colon == std::string_view::npos || colon == 0) {
      return false;
    }
    const std::string      name  = lower_ascii(header.substr(0, colon));
    const std::string_view value = trim_header(header.substr(colon + 1));
    if (name == "content-length") {
      if (has_length || !parse_integer(value, content_length)) {
        return false;
      }
      has_length = true;
    } else if (name == "content-type") {
      if (has_json || lower_ascii(trim_header(value.substr(0, value.find(';')))) != "application/json") {
        return false;
      }
      has_json = true;
    } else if (name == "transfer-encoding") {
      return false;
    }
  }
  body = response.substr(2);
  return has_json && has_length && body.size() == content_length;
}

bool is_string(const Json::Value &value, std::string_view pattern)
{
  return value.isString() && value.asString() == pattern;
}

bool valid_identity(std::string_view identity)
{
  return identity.size() == 64 && identity.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

bool unsigned_integer(const Json::Value &value, uint64_t limit, uint64_t &number)
{
  if ((value.type() != Json::intValue && value.type() != Json::uintValue) || !value.isUInt64()) {
    return false;
  }
  number = value.asUInt64();
  return number <= limit;
}

RC exchange(std::string_view path, const Json::Value *request, Json::Value &reply)
{
  int port;
  int timeout_ms;
  if (!get_integer_config("MINIOB_SEMANTIC_PORT", DEFAULT_PORT, 1, 65535, port) ||
      !get_integer_config("MINIOB_SEMANTIC_TIMEOUT_MS", DEFAULT_TIMEOUT_MS, 100, 30000, timeout_ms)) {
    return RC::INVALID_ARGUMENT;
  }

  const auto deadline = Clock::now() + std::chrono::milliseconds(timeout_ms);
  Socket     channel;
  if (channel.fd() < 0 || !connect_loopback(channel.fd(), port, deadline)) {
    LOG_WARN("could not connect to semantic provider on 127.0.0.1:%d", port);
    return RC::SEMANTIC_PROVIDER_ERROR;
  }

  std::string http = request ? "POST " : "GET ";
  http.append(path);
  http.append(" HTTP/1.1\r\nHost: 127.0.0.1:");
  http.append(std::to_string(port));
  http.append("\r\nX-MiniOB-Semantic: 1\r\nConnection: close\r\n");
  if (request) {
    Json::StreamWriterBuilder writer;
    writer["indentation"] = "";
    writer["emitUTF8"]    = true;
    const std::string body = Json::writeString(writer, *request);
    http.append("Content-Type: application/json\r\nContent-Length: ");
    http.append(std::to_string(body.size()));
    http.append("\r\n\r\n");
    http.append(body);
  } else {
    http.append("\r\n");
  }
  if (!send_request(channel.fd(), http, deadline)) {
    return RC::SEMANTIC_PROVIDER_ERROR;
  }

  std::string response;
  if (!receive_response(channel.fd(), response, deadline)) {
    return RC::SEMANTIC_PROVIDER_ERROR;
  }
  int              status;
  std::string_view body;
  if (!parse_http_response(response, status, body)) {
    return RC::SEMANTIC_PROVIDER_ERROR;
  }
  Json::CharReaderBuilder parser;
  Json::CharReaderBuilder::strictMode(&parser.settings_);
  parser["stackLimit"] = 32;
  parser["skipBom"]    = false;
  const std::unique_ptr<Json::CharReader> reader(parser.newCharReader());
  try {
    if (!reader->parse(body.data(), body.data() + body.size(), &reply, nullptr) || !reply.isObject()) {
      return RC::JSON_PARSE_FAILED;
    }
  } catch (const Json::RuntimeError &) {
    return RC::JSON_PARSE_FAILED;
  }

  if (status != 200) {
    std::string error = reply["error"].isString() ? reply["error"].asString() : "invalid_error";
    if (error.empty() || error.size() > 64 || error.find_first_not_of("abcdefghijklmnopqrstuvwxyz_") != std::string::npos) {
      error = "invalid_error";
    }
    LOG_WARN("semantic provider request failed. status=%d, code=%s", status, error.c_str());
    return status == 422 && error == "output_budget_exhausted" ? RC::SEMANTIC_BUDGET_EXCEEDED : RC::SEMANTIC_PROVIDER_ERROR;
  }
  return RC::SUCCESS;
}

}  // namespace

RC semantic_model_namespace(std::string &identity)
{
  identity.clear();
  Json::Value reply;
  const RC rc = exchange("/semantic/v1/model", nullptr, reply);
  if (rc != RC::SUCCESS) {
    return rc;
  }
  if (reply.size() != 1 || !reply["identity"].isString() || !valid_identity(reply["identity"].asString())) {
    return RC::JSON_PARSE_FAILED;
  }
  identity = reply["identity"].asString();
  return RC::SUCCESS;
}

RC semantic_classify_batch(const std::string &identity, const std::string &rule,
    const std::vector<SemanticInput> &rows, uint64_t max_output_tokens, SemanticBatchResult &result)
{
  result = {};
  if (!valid_identity(identity) || rule.empty() || rule.size() > SEMANTIC_MAX_RULE_BYTES || rows.empty() ||
      rows.size() > SEMANTIC_MAX_BATCH_ROWS || max_output_tokens == 0 || max_output_tokens > SEMANTIC_MAX_BATCH_OUTPUT_TOKENS) {
    return RC::INVALID_ARGUMENT;
  }
  Json::Value inputs(Json::arrayValue);
  for (size_t i = 0; i < rows.size(); i++) {
    const auto &row = rows[i];
    if (row.text.size() > SEMANTIC_MAX_TEXT_BYTES) {
      return RC::INVALID_ARGUMENT;
    }
    for (size_t previous = 0; previous < i; previous++) {
      if (rows[previous].id == row.id) {
        return RC::INVALID_ARGUMENT;
      }
    }
    Json::Value entry(Json::objectValue);
    entry["id"]   = row.id;
    entry["text"] = row.text;
    inputs.append(std::move(entry));
  }

  Json::Value request(Json::objectValue);
  request["identity"]          = identity;
  request["rule"]              = rule;
  request["rows"]              = std::move(inputs);
  request["max_output_tokens"] = Json::UInt64(max_output_tokens);

  Json::Value response;
  const RC rc = exchange("/semantic/v1/classify", &request, response);
  if (rc != RC::SUCCESS) {
    return rc;
  }
  SemanticBatchResult parsed;
  const Json::Value &verdicts = response["verdicts"];
  if (response.size() != 4 || !is_string(response["identity"], identity) || !verdicts.isArray() ||
      verdicts.size() != rows.size() || !response.isMember("usage") ||
      !unsigned_integer(response["charged_output_tokens"], max_output_tokens, parsed.charged_output_tokens) ||
      parsed.charged_output_tokens == 0) {
    return RC::JSON_PARSE_FAILED;
  }

  const Json::Value &usage = response["usage"];
  if (usage.isNull()) {
    if (parsed.charged_output_tokens != max_output_tokens) {
      return RC::JSON_PARSE_FAILED;
    }
  } else {
    if (!usage.isObject() || usage.size() != 2 ||
        !unsigned_integer(usage["input_tokens"], MAX_JSON_INTEGER, parsed.usage.input_tokens) ||
        !unsigned_integer(usage["output_tokens"], max_output_tokens, parsed.usage.output_tokens) ||
        parsed.usage.input_tokens == 0 || parsed.usage.output_tokens != parsed.charged_output_tokens) {
      return RC::JSON_PARSE_FAILED;
    }
    parsed.usage.known = true;
  }

  parsed.verdicts.resize(rows.size());
  bool seen[SEMANTIC_MAX_BATCH_ROWS] = {};
  for (const auto &verdict : verdicts) {
    if (!verdict.isObject() || verdict.size() != 2 || !verdict["matched"].isBool()) {
      return RC::JSON_PARSE_FAILED;
    }
    uint64_t id;
    if (!unsigned_integer(verdict["id"], UINT32_MAX, id)) {
      return RC::JSON_PARSE_FAILED;
    }
    size_t index = 0;
    while (index < rows.size() && rows[index].id != id) {
      index++;
    }
    if (index == rows.size() || seen[index]) {
      return RC::JSON_PARSE_FAILED;
    }
    seen[index]            = true;
    parsed.verdicts[index] = {rows[index].id, verdict["matched"].asBool()};
  }
  result = std::move(parsed);
  return RC::SUCCESS;
}
