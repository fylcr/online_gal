#include <emscripten/proxying.h>
#include <emscripten/threading.h>
#include <pthread.h>

// The browser owns the OnlineGal byte source. Asyncify suspends engine calls
// made there. Decoder threads proxy the same request and wait for completion.
EM_ASYNC_JS(double, onlineGalFileRequest, (const char* path, double offset,
                                       int32_t size, void* buffer), {
    return await Module['onlineGalFileIO'](UTF8ToString(path), offset, size, buffer);
});

struct OnlineGalFileRequest {
    const char* path;
    double offset;
    int32_t size;
    void* buffer;
    double result = -1;
};

extern "C" EMSCRIPTEN_KEEPALIVE void onlineGalFinishFileRequest(
    em_proxying_ctx* context, OnlineGalFileRequest* request, double result)
{
    request->result = result;
    emscripten_proxy_finish(context);
}

EM_JS(void, onlineGalStartFileRequest, (em_proxying_ctx* context,
                                      OnlineGalFileRequest* request, const char* path,
                                      double offset, int32_t size, void* buffer), {
    Module['onlineGalFileIO'](UTF8ToString(path), offset, size, buffer).then(
        (result) => _onlineGalFinishFileRequest(context, request, result),
        () => _onlineGalFinishFileRequest(context, request, -1));
});

static double onlineGalRead(const char* path, double offset, int32_t size, void* buffer)
{
    if (emscripten_is_main_browser_thread())
        return onlineGalFileRequest(path, offset, size, buffer);

    // Use a private queue whose callbacks can schedule async browser work.
    static em_proxying_queue* queue = em_proxying_queue_create();
    OnlineGalFileRequest request{path, offset, size, buffer};
    if (queue && emscripten_proxy_sync_with_ctx(queue, emscripten_main_runtime_thread_id(),
        [](em_proxying_ctx* context, void* data) {
            auto* pending = static_cast<OnlineGalFileRequest*>(data);
            onlineGalStartFileRequest(context, pending, pending->path,
                                     pending->offset, pending->size, pending->buffer);
        }, &request))
        return request.result;
    return -1;
}

static double wasmFileGetSize(const char* url)
{
    return onlineGalRead(url, 0, -1, nullptr);
}

static int wasmFileReadRange(const char* url, tjs_uint64 offset, int32_t size, void* buffer)
{
    return static_cast<int>(onlineGalRead(url, static_cast<double>(offset), size, buffer));
}

static int wasmFileExists(const char* url)
{
    return wasmFileGetSize(url) >= 0;
}
