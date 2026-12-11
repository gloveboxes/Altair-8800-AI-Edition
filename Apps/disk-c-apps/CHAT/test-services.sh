#!/bin/sh
# Build/run native tests of the app's service operation payloads.
set -eu
cd "$(dirname "$0")"
mkdir -p build
cc -std=c11 -O1 -Wno-deprecated-non-prototype -I ../../COMMON -x c - \
    -o build/chat-service-test <<'EOF'
#include <assert.h>
#define main chat_application_main
#include "CHATC11.C"
#undef main

static int appended, append_calls, submitted, stream_offset, fail_submit;
static int waiting, fail_stream, idle_forever, idle_polls, timer_armed;
static const char *temperature_env, *server_ip_env;
static int env_init_failure, temperature_writes;
static char sent_request[REQUEST_BUFFER_LENGTH];
static const char stream_text[] = "Hello\nworld\n\nnext\r!";

/* CHAT.SYS through BDOS open/read/close; records are padded with ^Z. */
static const char *system_file;
static int system_offset, dma_default;
int bdos(int f, int v)
{
    int length;
    if (f == 26) { dma_default = v == 0x80; return 0; }
    if (f == 15) {
        assert(!dma_default && system_fcb[0] == 0);
        assert(memcmp(system_fcb + 1, "CHAT    SYS", 11) == 0);
        system_offset = 0;
        return system_file ? 0 : 0xff;
    }
    if (f == 16) return 0;
    assert(f == 20 && system_file);
    length = (int)strlen(system_file) - system_offset;
    if (length <= 0) return 1;
    if (length > 128) length = 128;
    memset(system_record, 26, 128);
    memcpy(system_record, system_file + system_offset, length);
    system_offset += length;
    return 0;
}
int svc_start_timer(int id, unsigned ms) { assert(id == 1 && ms == 30000); timer_armed = 1; idle_polls = 0; return 0; }
/* Idle deadline expires after a few empty polls when the stream stalls. */
int svc_timer_active(int id) { assert(id == 1 && timer_armed); return idle_polls < 3; }
static int diagnostics = 1;
int svc_error_output(int enabled) { int previous = diagnostics; diagnostics = enabled != 0; return previous; }

int svc_operation_send(int group, int op, const void *payload, int len, void *response, int capacity)
{
    const char *data = payload;
    char *reply = response;
    if (group == SERVICE_GROUP_ENVIRONMENT) {
        char key[17];
        const char *value;
        if (op == 1) { assert(len == 0); return env_init_failure; }
        assert((unsigned char)data[0] > 0 && (unsigned char)data[0] <= 16);
        memcpy(key, data + 1, (unsigned char)data[0]);
        key[(unsigned char)data[0]] = 0;
        if (op == 2 && strcmp(key, "TEST") != 0) {
            value = strcmp(key, "CHAT_TEMPERATURE") == 0 ? temperature_env :
                    strcmp(key, "CHAT_SERVER_IP") == 0 ? server_ip_env : NULL;
            /* A missing optional key must not print "Service I/O error 20". */
            if (!value) { assert(!diagnostics); return ENV_ERROR_NOT_FOUND; }
            assert(strlen(value) <= capacity);
            memcpy(reply, value, strlen(value));
            return strlen(value);
        }
        if (op == 3 && strcmp(key, "TEST") != 0) {
            if (strcmp(key, "CHAT_TEMPERATURE") == 0) temperature_writes++;
            return 0;
        }
        assert((unsigned char)data[0] == 4);
        assert(memcmp(data + 1, "TEST", 4) == 0);
        if (op == 2) { memcpy(reply, "value", 5); return 5; }
        assert(op == 3 && len == 10 && data[5] == 3 && data[6] == 0);
        assert(memcmp(data + 7, "abc", 3) == 0);
        return 0;
    }
    assert(group == SERVICE_GROUP_CHAT);
    if (op == 0) {
        appended = append_calls = submitted = stream_offset = 0;
        waiting = 1;
        return 0;
    }
    if (op == 2) return 0;
    if (op == 1) {
        assert(len > 0 && len <= 2047);
        assert(memchr(data, 0, len) == NULL);
        assert(appended + len < sizeof(sent_request));
        memcpy(sent_request + appended, data, len);
        appended += len;
        sent_request[appended] = 0;
        append_calls++;
        return 0;
    }
    if (op == 3) { submitted++; return fail_submit ? -5 : 0; }
    assert(op == 5 && len == 2 && data[0] == 0 && data[1] == 1);
    assert(submitted && capacity == 259);
    reply[1] = reply[2] = 0;
    if (waiting || idle_forever) {
        /* Pending stream: empty read with WAITING status. */
        waiting = 0;
        idle_polls++;
        reply[0] = 1;
        return 3;
    }
    if (stream_offset == sizeof(stream_text) - 1) {
        reply[0] = fail_stream ? 3 : 0;
        return 3;
    }
    reply[0] = 1;
    reply[1] = 1;
    reply[3] = stream_text[stream_offset++];
    return 4;
}

static void check_system_prompt(void)
{
    static char text[1200];
    memset(text, 'p', 200);
    text[130] = '\n';
    text[200] = 0;
    system_file = text;
    assert(chat_load_system_prompt() == 0 && dma_default);
    assert(strcmp(system_prompt, text) == 0);
    /* A file filling whole records ends at BDOS end of file. */
    text[128] = 0;
    assert(chat_load_system_prompt() == 0 && strcmp(system_prompt, text) == 0);
    memset(text, 'q', 1199);
    text[1199] = 0;
    assert(chat_load_system_prompt() == 0);
    assert(strlen(system_prompt) == SYSTEM_PROMPT_LENGTH - 1);
    system_file = NULL;
    assert(chat_load_system_prompt() < 0 && dma_default);
    system_prompt[0] = 0;
    temperature_writes = 0;
}

static void check_request(void)
{
    char json[REQUEST_BUFFER_LENGTH], exact[REQUEST_BUFFER_LENGTH];
    int length;
    length = json_generate_chat_request("system\n", NULL, NULL, 0, json, sizeof(json));
    assert(length == strlen(json));
    snprintf(exact, sizeof(exact),
             "{\"model\":\"gemma3:1b\",\"messages\":[{\"role\":\"system\",\"content\":\"system\\n\"}],"
             "\"max_tokens\":1024%s%s,\"stream\":true,\"reasoning_effort\":\"none\"}",
             temperature_value[0] ? ",\"temperature\":" : "", temperature_value);
    assert(strcmp(json, exact) == 0);
    {
        char guarded[REQUEST_BUFFER_LENGTH + 2];
        memset(guarded, '!', sizeof(guarded));
        assert(json_generate_chat_request("system\n", NULL, NULL, 0,
                                         guarded + 1, length + 1) == length);
        assert(guarded[0] == '!' && guarded[length + 2] == '!');
        memset(guarded, '!', sizeof(guarded));
        assert(json_generate_chat_request("system\n", NULL, NULL, 0,
                                         guarded + 1, length) < 0);
        assert(guarded[0] == '!' && guarded[length + 1] == '!');
    }
}

/* An oversized middle message fails the build rather than leaving a gap
   between the turns that do fit. */
static void check_history_overflow(void)
{
    static char big[600], json[512];
    static const uint8_t types[] = { MESSAGE_TYPE_USER, MESSAGE_TYPE_ASSISTANT, MESSAGE_TYPE_USER };
    char *texts[3];
    memset(big, 'x', sizeof(big) - 1);
    texts[0] = "first";
    texts[1] = big;
    texts[2] = "last";
    assert(json_generate_chat_request("system", types, texts, 3, json, sizeof(json)) < 0);
    texts[1] = "middle";
    assert(json_generate_chat_request("system", types, texts, 3, json, sizeof(json)) > 0);
    assert(strstr(json, "\"first\"},{\"role\":\"assistant\",\"content\":\"middle\"") != NULL);
}

int main(void)
{
    char env[16];
    char text[1501];
    int i;
    assert(env_initialize() == 0);
    assert(env_get_value("TEST", env, sizeof(env)) == 0);
    assert(strcmp(env, "value") == 0);
    assert(env_set_value("TEST", "abc") == 0);
    assert(chat_initialize() == 0);
    check_system_prompt();
    check_request();
    check_history_overflow();
    assert(chat_store_temperature("default") == 0 && temperature_value[0] == 0);
    check_request();
    temperature_env = "default";
    assert(chat_load_environment() == 0 && temperature_value[0] == 0);
    assert(temperature_writes == 0);
    temperature_env = NULL;
    assert(chat_load_environment() == 0 && temperature_writes == 1);
    assert(server_ip[0] == 0);
    server_ip_env = "192.168.1.227";
    assert(chat_load_environment() == 0 && strcmp(server_ip, "192.168.1.227") == 0);
    server_ip_env = NULL;
    assert(chat_load_environment() == 0 && server_ip[0] == 0);
    assert(chat_store_temperature("0.7") == 0 && strcmp(temperature_value, "0.7") == 0);
    check_request();
    env_init_failure = -17;
    assert(chat_load_environment() < 0);
    env_init_failure = 0;
    memset(text, 'a', 1500);
    text[1500] = 0;
    for (i = 0; i < 3; i++)
        chat_add_message(MESSAGE_TYPE_ASSISTANT, text);
    assert(chat_send_request() == 0);
    assert(append_calls >= 3 && appended > 4094 && submitted == 1);
    assert(strstr(sent_request, "\"reasoning_effort\":\"none\"") != NULL);
    assert(strcmp(response_buffer, "Hello world\n\nnext!") == 0);
    assert(!response_truncated);
    /* FAILED: error text is shown but neither it nor the user turn is kept. */
    fail_stream = 1;
    chat_add_message(MESSAGE_TYPE_USER, "hi");
    i = message_count;
    assert(chat_send_request() < 0 && response_failed);
    assert(message_count == i && strcmp(message_texts[i - 1], "hi") == 0);
    chat_drop_failed_turn();
    assert(message_count == i - 1 && message_types[i - 2] == MESSAGE_TYPE_ASSISTANT);
    chat_drop_failed_turn();
    assert(message_count == i - 1);
    fail_stream = 0;
    assert(chat_send_request() == 0 && !response_failed && message_count == i);
    /* A stalled stream ends at the idle deadline instead of hanging. */
    idle_forever = 1;
    assert(chat_receive_response(response_buffer, ASSISTANT_RESPONSE_LENGTH, false) == 0);
    assert(idle_polls == 3 && !response_failed);
    idle_forever = 0;
    fail_submit = 1;
    assert(chat_send_request() < 0);
    puts("chat service tests passed");
    return 0;
}
EOF
./build/chat-service-test
