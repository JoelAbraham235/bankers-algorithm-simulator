FROM gcc:14
WORKDIR /app
COPY server.c index.html ./
RUN gcc -O2 server.c -o server
ENV PORT=8080
CMD ["./server"]
