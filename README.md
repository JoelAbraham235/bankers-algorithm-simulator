# Banker's Algorithm Simulator

Deadlock avoidance visualiser. The algorithm runs in C (`server.c`); `index.html` displays and animates the results.

## Run

Linux / macOS:

    gcc server.c -o server
    ./server

Windows (MinGW):

    gcc server.c -o server.exe -lws2_32
    server.exe

Run it from this folder, then open http://localhost:8080
