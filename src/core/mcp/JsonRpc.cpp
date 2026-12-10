#include "od/core/mcp/JsonRpc.hpp"

namespace od::core::mcp {
namespace {

using nlohmann::json;

RpcMessage invalid(std::string why, json id = nullptr) {
  RpcMessage m;
  m.kind = RpcMessage::Kind::Invalid;
  m.errorMessage = std::move(why);
  m.id = std::move(id);
  return m;
}

bool validId(const json& id) {
  return id.is_string() || id.is_number_integer() || id.is_number_unsigned();
}

RpcMessage one(const json& v) {
  if (!v.is_object()) {
    return invalid("message is not an object");
  }
  const auto ver = v.find("jsonrpc");
  if (ver == v.end() || *ver != "2.0") {
    return invalid("missing jsonrpc 2.0", v.value("id", json()));
  }
  RpcMessage m;
  const auto id = v.find("id");
  const auto method = v.find("method");
  if (method != v.end()) {
    if (!method->is_string()) {
      return invalid("method is not a string", id != v.end() ? *id : json());
    }
    m.method = method->get<std::string>();
    if (const auto p = v.find("params"); p != v.end()) {
      if (!p->is_object() && !p->is_array()) {
        return invalid("params must be an object or array", id != v.end() ? *id : json());
      }
      m.params = *p;
    } else {
      m.params = json::object();
    }
    if (id == v.end()) {
      m.kind = RpcMessage::Kind::Notification;
      return m;
    }
    if (!validId(*id)) {
      return invalid("invalid id");
    }
    m.kind = RpcMessage::Kind::Request;
    m.id = *id;
    return m;
  }
  if (id == v.end() || !(validId(*id) || id->is_null())) {
    return invalid("response without a valid id");
  }
  m.id = *id;
  const auto result = v.find("result");
  const auto error = v.find("error");
  if ((result != v.end()) == (error != v.end())) {
    return invalid("response needs exactly one of result and error", m.id);
  }
  if (result != v.end()) {
    m.kind = RpcMessage::Kind::Result;
    m.result = *result;
    return m;
  }
  if (!error->is_object()) {
    return invalid("error is not an object", m.id);
  }
  const auto code = error->find("code");
  m.kind = RpcMessage::Kind::Error;
  m.errorCode = code != error->end() && code->is_number_integer() ? code->get<int>() : rpc::kInternalError;
  const auto msg = error->find("message");
  m.errorMessage = msg != error->end() && msg->is_string() ? msg->get<std::string>() : "error";
  if (const auto d = error->find("data"); d != error->end()) {
    m.errorData = *d;
  }
  return m;
}

}  // namespace

std::vector<RpcMessage> parseValue(const json& value) {
  std::vector<RpcMessage> out;
  if (value.is_array()) {
    if (value.empty()) {
      out.push_back(invalid("empty batch"));
    }
    for (const auto& v : value) {
      out.push_back(one(v));
    }
  } else {
    out.push_back(one(value));
  }
  return out;
}

std::vector<RpcMessage> parseFrame(std::string_view text) {
  json v = json::parse(text.begin(), text.end(), nullptr, /*allow_exceptions=*/false);
  if (v.is_discarded()) {
    RpcMessage m = invalid("parse error");
    m.errorCode = rpc::kParseError;
    return {m};
  }
  return parseValue(v);
}

json makeRequest(const json& id, std::string_view method, json params) {
  json m{{"jsonrpc", "2.0"}, {"id", id}, {"method", method}};
  if (!params.is_null()) {
    m["params"] = std::move(params);
  }
  return m;
}

json makeNotification(std::string_view method, json params) {
  json m{{"jsonrpc", "2.0"}, {"method", method}};
  if (!params.is_null()) {
    m["params"] = std::move(params);
  }
  return m;
}

json makeResult(const json& id, json result) {
  return {{"jsonrpc", "2.0"}, {"id", id}, {"result", std::move(result)}};
}

json makeError(const json& id, int code, std::string_view message) {
  return {{"jsonrpc", "2.0"}, {"id", id}, {"error", {{"code", code}, {"message", message}}}};
}

}  // namespace od::core::mcp
