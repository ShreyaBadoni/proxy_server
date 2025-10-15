#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <semaphore.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netdb.h>
#include <time.h>

#define MAX_BYTES 4096
#define MAX_CLIENTS 400
#define MAX_CACHE_SIZE 200*(1<<20)
#define MAX_ELEMENT_SIZE 10*(1<<20)

typedef struct cache_element {
    char* data;
    int len;
    char* url;
    time_t lru_time;
    struct cache_element* next;
} cache_element;

cache_element* head = NULL;
int cache_size = 0;
pthread_mutex_t cache_lock;
sem_t semaphore;

// ---------- Cache Functions ----------

cache_element* find_in_cache(char* url) {
    pthread_mutex_lock(&cache_lock);
    cache_element* curr = head;
    while(curr) {
        if(strcmp(curr->url, url) == 0) {
            curr->lru_time = time(NULL);
            pthread_mutex_unlock(&cache_lock);
            return curr;
        }
        curr = curr->next;
    }
    pthread_mutex_unlock(&cache_lock);
    return NULL;
}

void remove_oldest_cache() {
    pthread_mutex_lock(&cache_lock);
    if(!head) { pthread_mutex_unlock(&cache_lock); return; }

    cache_element *prev = NULL, *oldest_prev = NULL;
    cache_element *curr = head;
    cache_element *oldest = head;

    while(curr) {
        if(curr->lru_time < oldest->lru_time) {
            oldest = curr;
            oldest_prev = prev;
        }
        prev = curr;
        curr = curr->next;
    }

    if(oldest_prev) {
        oldest_prev->next = oldest->next;
    } else {
        head = oldest->next;
    }

    cache_size -= oldest->len + strlen(oldest->url) + sizeof(cache_element);
    free(oldest->data);
    free(oldest->url);
    free(oldest);
    pthread_mutex_unlock(&cache_lock);
}

void add_cache_element(char* data, int size, char* url) {
    int element_size = size + strlen(url) + sizeof(cache_element);
    if(element_size > MAX_ELEMENT_SIZE) return;

    pthread_mutex_lock(&cache_lock);
    while(cache_size + element_size > MAX_CACHE_SIZE) {
        remove_oldest_cache();
    }

    cache_element* elem = (cache_element*) malloc(sizeof(cache_element));
    elem->data = (char*) malloc(size);
    memcpy(elem->data, data, size);
    elem->len = size;

    elem->url = (char*) malloc(strlen(url)+1);
    strcpy(elem->url, url);

    elem->lru_time = time(NULL);
    elem->next = head;
    head = elem;
    cache_size += element_size;
    pthread_mutex_unlock(&cache_lock);
}

// ---------- Remote Server ----------

int connect_remote(char* host, int port) {
    struct hostent* h = gethostbyname(host);
    if(!h) return -1;

    int sock = socket(AF_INET, SOCK_STREAM, 0);
    if(sock < 0) return -1;

    struct sockaddr_in server_addr;
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(port);
    memcpy(&server_addr.sin_addr, h->h_addr, h->h_length);

    if(connect(sock, (struct sockaddr*)&server_addr, sizeof(server_addr)) < 0) {
        close(sock);
        return -1;
    }
    return sock;
}

// ---------- Handle Request ----------

int handle_request(int clientSocket, char* host, char* path) {
    char url[2048];
    snprintf(url, sizeof(url), "%s%s", host, path);

    cache_element* cache_hit = find_in_cache(url);
    if(cache_hit) {
        printf("Cache HIT: %s\n", url);
        send(clientSocket, cache_hit->data, cache_hit->len, 0);
        return 1; // cache hit
    }

    printf("Cache MISS: %s, fetching from remote server...\n", url);

    int remoteSock = connect_remote(host, 80);
    if(remoteSock < 0) {
        printf("Failed to connect remote server %s\n", host);
        return 0;
    }

    char request[MAX_BYTES];
    snprintf(request, sizeof(request),
        "GET %s HTTP/1.0\r\nHost: %s\r\nConnection: close\r\n\r\n",
        path, host);

    send(remoteSock, request, strlen(request), 0);

    char buffer[MAX_BYTES];
    char* full_response = malloc(1);
    int total_len = 0;

    int n;
    while((n = recv(remoteSock, buffer, MAX_BYTES, 0)) > 0) {
        send(clientSocket, buffer, n, 0);

        full_response = realloc(full_response, total_len + n);
        memcpy(full_response + total_len, buffer, n);
        total_len += n;
    }

    add_cache_element(full_response, total_len, url);
    free(full_response);
    close(remoteSock);
    return 0; // fetched from server
}

// ---------- Thread Function ----------

void* thread_fn(void* arg) {
    sem_wait(&semaphore);
    int clientSocket = *(int*)arg;

    char buffer[MAX_BYTES];
    bzero(buffer, MAX_BYTES);
    int bytes = recv(clientSocket, buffer, MAX_BYTES, 0);
    if(bytes <= 0) { close(clientSocket); sem_post(&semaphore); return NULL; }

    printf("\n--- New Client Request ---\n%s\n", buffer);
    fflush(stdout);

    char method[10], path[1024], host[1024];
    sscanf(buffer, "%s %s", method, path);

    char* host_ptr = strstr(buffer, "Host: ");
    if(host_ptr) sscanf(host_ptr, "Host: %s", host);

    printf("Parsed Request -> Method: %s, Host: %s, Path: %s\n", method, host, path);
    fflush(stdout);

    if(strcmp(method, "GET") == 0) {
        handle_request(clientSocket, host, path);
    } else {
        char error_msg[] = "HTTP/1.1 501 Not Implemented\r\nContent-Length: 0\r\n\r\n";
        send(clientSocket, error_msg, strlen(error_msg), 0);
    }

    shutdown(clientSocket, SHUT_RDWR);
    close(clientSocket);
    sem_post(&semaphore);
    return NULL;
}

// ---------- Main ----------

int main(int argc, char* argv[]) {
    int port = 8888;
    if(argc == 2) port = atoi(argv[1]);

    pthread_mutex_init(&cache_lock, NULL);
    sem_init(&semaphore, 0, MAX_CLIENTS);

    int serverSock = socket(AF_INET, SOCK_STREAM, 0);
    if(serverSock < 0) { perror("socket"); exit(1); }

    int reuse = 1;
    setsockopt(serverSock, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

    struct sockaddr_in server_addr;
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(port);
    server_addr.sin_addr.s_addr = INADDR_ANY;

    if(bind(serverSock, (struct sockaddr*)&server_addr, sizeof(server_addr)) < 0) {
        perror("bind");
        exit(1);
    }

    listen(serverSock, MAX_CLIENTS);
    printf("Starting proxy server at port %d\n", port);

    pthread_t tid[MAX_CLIENTS];
    int i = 0;
    while(1) {
        struct sockaddr_in client_addr;
        socklen_t len = sizeof(client_addr);
        int clientSock = accept(serverSock, (struct sockaddr*)&client_addr, &len);
        if(clientSock < 0) continue;

        pthread_create(&tid[i++], NULL, thread_fn, &clientSock);
        if(i >= MAX_CLIENTS) i = 0; // wrap around
    }

    close(serverSock);
    return 0;
}
