#include "httplib.h"

#include <cstdlib>
#include <iostream>

int main() {
    httplib::Server server;

    server.Get("/health", [](const httplib::Request &, httplib::Response &res) {
        res.set_content(R"({"status":"ok","service":"dispatch-engine"})", "application/json");
    });

    const char *port_env = std::getenv("DISPATCH_ENGINE_PORT");
    const int port = port_env ? std::atoi(port_env) : 8080;

    std::cout << "dispatch-engine listening on http://0.0.0.0:" << port << std::endl;

    if (!server.listen("0.0.0.0", port)) {
        std::cerr << "failed to bind to port " << port << std::endl;
        return 1;
    }

    return 0;
}
