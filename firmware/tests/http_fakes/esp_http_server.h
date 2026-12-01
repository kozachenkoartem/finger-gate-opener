#pragma once
#include "esp_err.h"
#include <cstddef>
#include <map>
#include <string>
using httpd_handle_t = void*;
enum httpd_method_t { HTTP_GET, HTTP_POST, HTTP_DELETE };
struct httpd_req_t {
    void* user_ctx = nullptr; const char* uri = ""; httpd_method_t method = HTTP_GET; int content_len = 0;
    std::map<std::string, std::string> headers, response_headers;
    std::string body, status, response, response_type; size_t position = 0; bool fail_send = false, block_send = false;
};
struct httpd_uri_t { const char* uri; httpd_method_t method; esp_err_t (*handler)(httpd_req_t*); void* user_ctx; };
constexpr int HTTPD_SOCK_ERR_TIMEOUT = -2;
size_t httpd_req_get_hdr_value_len(httpd_req_t*, const char*);
esp_err_t httpd_req_get_hdr_value_str(httpd_req_t*, const char*, char*, size_t);
int httpd_req_to_sockfd(httpd_req_t*);
int httpd_req_recv(httpd_req_t*, char*, size_t);
esp_err_t httpd_resp_set_status(httpd_req_t*, const char*);
esp_err_t httpd_resp_set_type(httpd_req_t*, const char*);
esp_err_t httpd_resp_set_hdr(httpd_req_t*, const char*, const char*);
esp_err_t httpd_resp_send(httpd_req_t*, const char*, long);
esp_err_t httpd_resp_send_chunk(httpd_req_t*, const char*, long);
esp_err_t httpd_resp_sendstr_chunk(httpd_req_t*, const char*);
esp_err_t httpd_register_uri_handler(httpd_handle_t, const httpd_uri_t*);
