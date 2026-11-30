#pragma once
#include "esp_http_server.h"
#include <cstdint>
struct httpd_config_t { int ctrl_port, max_uri_handlers, max_open_sockets, send_wait_timeout, recv_wait_timeout, max_resp_headers, stack_size; };
struct httpd_ssl_config_t { httpd_config_t httpd; int tls_handshake_timeout_ms, port_secure; const uint8_t* servercert; size_t servercert_len; const uint8_t* prvtkey_pem; size_t prvtkey_len; };
#define HTTPD_SSL_CONFIG_DEFAULT() httpd_ssl_config_t{}
esp_err_t httpd_ssl_start(httpd_handle_t*, const httpd_ssl_config_t*);
esp_err_t httpd_ssl_stop(httpd_handle_t);
