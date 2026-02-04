#include "http_server.h"
#include "db_manager.h"
#include <iostream>
#include <signal.h>

HttpServer* server = nullptr;

void signalHandler(int signum) {
    std::cout << "\nShutting down server..." << std::endl;
    if (server) {
        server->stop();
    }
    exit(signum);
}

int main(int argc, char* argv[]) {
    signal(SIGINT, signalHandler);
    signal(SIGTERM, signalHandler);

    DbManager dbManager;

    if (!dbManager.connect("localhost", "library", "roflan", "Begemot12345")) {
        std::cerr << "Failed to connect to database" << std::endl;
        return 1;
    }

    std::cout << "Connected to database successfully" << std::endl;

    server = new HttpServer("0.0.0.0", 8080, &dbManager);

    if (!server->start()) {
        std::cerr << "Failed to start server" << std::endl;
        delete server;
        return 1;
    }

    std::cout << "\n==================================================" << std::endl;
    std::cout << "Server is running on http://localhost:8080" << std::endl;
    std::cout << "==================================================" << std::endl;
    std::cout << "\nOpen your browser and go to: http://localhost:8080" << std::endl;
    std::cout << "\nPress Ctrl+C to stop the server\n" << std::endl;

    server->run();

    delete server;
    return 0;
}
