#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../COMMON/DXSVC.H"

/*
 * CHATC11 - dcc C11 CP/M 2.2 chat client for the Altair 8800 emulator.
 *
 * Chats with an Ollama server through its OpenAI-compatible
 * /v1/chat/completions API, using the framed chat service; the firmware
 * owns the server address. Console output uses a fully buffered stdout.
 *
 * Build with dccmake:
 *   dccmake
 */

#define CHAT_VERSION "2.0-c11"

enum {
    MESSAGE_TYPE_USER = 1,
    MESSAGE_TYPE_ASSISTANT = 2,

    MESSAGE_HISTORY_LIMIT = 20,
    SYSTEM_PROMPT_LENGTH = 1024,
    USER_INPUT_LENGTH = 256,
    ASSISTANT_RESPONSE_LENGTH = 8192,
    REQUEST_BUFFER_LENGTH = 8192,
    CONFIG_VALUE_LENGTH = 16,
    MODEL_NAME_LENGTH = 64,
    SERVER_IP_LENGTH = 16,

    BDOS_OPEN_FILE = 15,
    BDOS_CLOSE_FILE = 16,
    BDOS_READ_SEQUENTIAL = 20,
    BDOS_SET_DMA = 26,
    CPM_DEFAULT_DMA = 0x80,
    CPM_FCB_LENGTH = 36,
    CPM_RECORD_LENGTH = 128,
    ENV_VALUE_BUFFER_LENGTH = 128,

    WRAP_LINE_WIDTH = 80,
    WRAP_WORD_BUFFER_SIZE = 80,
    CONSOLE_BUFFER_SIZE = 1024,

    CHAT_STATUS_EOF = 0,
    CHAT_STATUS_FAILED = 3,
    CHAT_IDLE_TIMEOUT_MS = 30000,

    ANSI_GREEN = 32,
    ANSI_YELLOW = 33,
    ANSI_CYAN = 36,

    ENV_VALUE_LENGTH = 256,
    ENV_STATUS_OK = 0,
    ENV_ERROR_NOT_FOUND = -20,
    ENV_COMMAND_INITIALIZE = 1,
    ENV_COMMAND_GET = 2,
    ENV_COMMAND_SET = 3
};

extern int bdos(int func, int val);

static char console_buffer[CONSOLE_BUFFER_SIZE];

static char system_prompt[SYSTEM_PROMPT_LENGTH];
static char max_tokens_value[CONFIG_VALUE_LENGTH];
static char temperature_value[CONFIG_VALUE_LENGTH];
static char model_name[MODEL_NAME_LENGTH];
static char server_ip[SERVER_IP_LENGTH];
static uint8_t system_fcb[CPM_FCB_LENGTH];
static uint8_t system_record[CPM_RECORD_LENGTH];
static uint8_t message_types[MESSAGE_HISTORY_LIMIT];
static uint8_t message_count;
static bool response_truncated;
static bool response_failed;

static char request_buffer[REQUEST_BUFFER_LENGTH];
static char response_buffer[ASSISTANT_RESPONSE_LENGTH];
static char *message_texts[MESSAGE_HISTORY_LIMIT];

static uint8_t wrap_column;
static bool wrap_soft_break;
static uint8_t wrap_word_length;
static char wrap_word_buffer[WRAP_WORD_BUFFER_SIZE];

static int install_console_buffer(void);
static int console_write_char(int code);
static int console_read_char(void);
static int console_move_cursor(int row, int col);
static int console_clear_screen(void);
static int console_set_color(int code);
static int console_reset_color(void);

static int env_initialize(void);
static int env_get_value(const char *key, char *val, int maxlen);
static int env_set_value(const char *key, const char *val);

static int json_append_text(char *buf, int *pos, int maxlen, const char *text);
static int json_append_escaped_text(char *buf, int *pos, int maxlen, const char *text);
static int json_generate_chat_request(const char *system_message, const uint8_t *types,
                  char *const *texts, int message_total, char *outbuf, int outsize);

static int chat_initialize(void);
static int chat_load_system_prompt(void);
static int chat_run_session(void);
static int chat_add_message(uint8_t type, const char *text);
static int chat_drop_oldest_message(void);
static void chat_drop_failed_turn(void);
static int chat_show_history(void);
static int chat_clear_history(void);
static int chat_send_request(void);
static int chat_receive_response(char *buffer, int bufsize, bool echo);
static int chat_print_wrapped(const char *text);
static int chat_history_memory_used(void);
static int chat_largest_free_block(void);
static int chat_read_line(char *buf, int max);
static int chat_load_environment(void);
static int chat_store_numeric_config(const char *value, char *destination, bool allow_decimal);
static int chat_store_max_tokens(const char *val);
static int chat_store_temperature(const char *val);
static int chat_store_model(const char *val);
static int chat_show_help(void);
static int chat_show_commands(void);
static bool chat_matches_command(const char *input, const char *full_command, const char *short_command);
static int wrap_reset(void);
static int wrap_flush_word(void);
static int wrap_write_char(int character_value);

static int install_console_buffer(void)
{
    return setvbuf(stdout, console_buffer, _IOFBF, CONSOLE_BUFFER_SIZE);
}

static int console_write_char(int code)
{
    return putchar(code & 0xff);
}

static int console_read_char(void)
{
    fflush(stdout);
    return bdos(1, 0) & 0xff;
}

static int console_move_cursor(int row, int col)
{
    printf("\033[%d;%dH", row, col);
    return 0;
}

static int console_clear_screen(void)
{
    printf("\033[2J\033[0m");
    console_move_cursor(1, 1);
    fflush(stdout);
    return 0;
}

static int console_set_color(int code)
{
    printf("\033[%dm", code);
    return 0;
}

static int console_reset_color(void)
{
    printf("\033[0m");
    return 0;
}

static int env_initialize(void)
{
    return svc_operation_send(SERVICE_GROUP_ENVIRONMENT, ENV_COMMAND_INITIALIZE, NULL, 0, NULL, 0);
}

static int env_get_value(const char *key, char *val, int maxlen)
{
    unsigned char request[17];
    /* ENV transactions are serialized; keep scratch off the 512-byte stack. */
    static char response[ENV_VALUE_LENGTH];
    int key_length = strlen(key);
    int length;
    int index;
    int diagnostics;

    val[0] = '\0';
    if (key_length < 1 || key_length > 16)
        return -1;
    request[0] = key_length;
    memcpy(request + 1, key, key_length);
    /* A missing key is an expected answer; report only real failures. */
    diagnostics = svc_error_output(0);
    length = svc_operation_send(SERVICE_GROUP_ENVIRONMENT, ENV_COMMAND_GET, request, key_length + 1,
                    response, ENV_VALUE_LENGTH - 1);
    svc_error_output(diagnostics);
    if (length < 0) {
        if (length != ENV_ERROR_NOT_FOUND && diagnostics)
            printf("\nService I/O error %d\n", -length);
        return length;
    }
    if (length >= maxlen)
        length = maxlen - 1;
    for (index = 0; index < length; index++)
        val[index] = response[index] & 0x7f;
    val[length] = '\0';
    return ENV_STATUS_OK;
}

static int env_set_value(const char *key, const char *val)
{
    static unsigned char request[274];
    int key_length = strlen(key);
    int value_length = strlen(val);

    if (key_length < 1 || key_length > 16 || value_length > 255)
        return -1;
    request[0] = key_length;
    memcpy(request + 1, key, key_length);
    request[key_length + 1] = value_length;
    request[key_length + 2] = 0;
    memcpy(request + key_length + 3, val, value_length);
    return svc_operation_send(SERVICE_GROUP_ENVIRONMENT, ENV_COMMAND_SET, request, key_length + value_length + 3,
                  NULL, 0);
}

static int json_append_text(char *buffer, int *pos, int buffer_size, const char *text)
{
    int write_position = *pos;

    while (*text != '\0') {
        if (write_position >= buffer_size - 1) {
            buffer[write_position] = '\0';
            return -1;
        }
        buffer[write_position++] = *text++;
    }
    buffer[write_position] = '\0';
    *pos = write_position;
    return 0;
}

static int json_append_escaped_text(char *buffer, int *pos, int buffer_size, const char *text)
{
    int write_position = *pos;

    while (*text != '\0') {
        uint8_t character_value = (uint8_t)*text++ & 0x7f;
        char escape = '\0';

        if (character_value == '"' || character_value == '\\')
            escape = (char)character_value;
        else if (character_value == '\n')
            escape = 'n';
        else if (character_value == '\r')
            escape = 'r';
        else if (character_value == '\t')
            escape = 't';

        if (escape != '\0') {
            if (write_position >= buffer_size - 2) {
                buffer[write_position] = '\0';
                return -1;
            }
            buffer[write_position++] = '\\';
            buffer[write_position++] = escape;
        } else {
            if (character_value < ' ')
                character_value = ' ';
            if (write_position >= buffer_size - 1) {
                buffer[write_position] = '\0';
                return -1;
            }
            buffer[write_position++] = (char)character_value;
        }
    }

    buffer[write_position] = '\0';
    *pos = write_position;
    return 0;
}

static int json_generate_chat_request(const char *system_message, const uint8_t *types,
                  char *const *texts, int message_total, char *outbuf, int outsize)
{
    int pos;
    const char *message_text;

    pos = 0;
    if (outsize > 0)
        outbuf[0] = '\0';

    if (json_append_text(outbuf, &pos, outsize, "{\"model\":\"") < 0)
        return -1;
    if (json_append_text(outbuf, &pos, outsize, model_name) < 0)
        return -1;
    if (json_append_text(outbuf, &pos, outsize, "\",\"messages\":[") < 0)
        return -1;
    if (json_append_text(outbuf, &pos, outsize,
                         "{\"role\":\"system\",\"content\":\"") < 0)
        return -1;
    if (json_append_escaped_text(outbuf, &pos, outsize, system_message) < 0)
        return -1;
    if (json_append_text(outbuf, &pos, outsize, "\"}") < 0)
        return -1;

    /* Any overflow fails the whole request; the caller drops the oldest
       message and rebuilds, so the history sent never has gaps. */
    for (int index = 0; index < message_total; index++) {
        message_text = texts[index];
        if (message_text == NULL)
            message_text = "";
        if (json_append_text(outbuf, &pos, outsize, ",{\"role\":\"") < 0 ||
            json_append_text(outbuf, &pos, outsize,
                             types[index] == MESSAGE_TYPE_ASSISTANT ? "assistant" : "user") < 0 ||
            json_append_text(outbuf, &pos, outsize, "\",\"content\":\"") < 0 ||
            json_append_escaped_text(outbuf, &pos, outsize, message_text) < 0 ||
            json_append_text(outbuf, &pos, outsize, "\"}") < 0)
            return -1;
    }

    if (json_append_text(outbuf, &pos, outsize, "],\"max_tokens\":") < 0)
        return -1;
    if (json_append_text(outbuf, &pos, outsize, max_tokens_value) < 0)
        return -1;
    if (temperature_value[0] != '\0') {
        if (json_append_text(outbuf, &pos, outsize, ",\"temperature\":") < 0 ||
            json_append_text(outbuf, &pos, outsize, temperature_value) < 0)
            return -1;
    }
    /* Thinking stays off: it delays the first visible reply text. */
    if (json_append_text(outbuf, &pos, outsize,
                         ",\"stream\":true,\"reasoning_effort\":\"none\"}") < 0)
        return -1;

    return pos;
}

static int chat_initialize(void)
{
    system_prompt[0] = '\0';
    strcpy(max_tokens_value, "1024");
    strcpy(temperature_value, "0.7");
    strcpy(model_name, "gemma3:1b");

    message_count = 0;
    response_truncated = false;
    for (int index = 0; index < MESSAGE_HISTORY_LIMIT; index++) {
        message_types[index] = 0;
        message_texts[index] = NULL;
    }
    return 0;
}

static int chat_load_system_prompt(void)
{
    int message_index;
    int index;
    uint8_t character_value;

    /* Direct BDOS reads keep stdio file support out of the binary. */
    memset(system_fcb, 0, sizeof(system_fcb));
    memcpy(system_fcb + 1, "CHAT    SYS", 11);
    bdos(BDOS_SET_DMA, (int)(intptr_t)system_record);
    if ((bdos(BDOS_OPEN_FILE, (int)(intptr_t)system_fcb) & 0xff) == 0xff) {
        bdos(BDOS_SET_DMA, CPM_DEFAULT_DMA);
        printf("Error: missing CHAT.SYS\n");
        fflush(stdout);
        return -1;
    }

    message_index = 0;
    while (message_index < SYSTEM_PROMPT_LENGTH - 1 &&
           bdos(BDOS_READ_SEQUENTIAL, (int)(intptr_t)system_fcb) == 0) {
        for (index = 0; index < CPM_RECORD_LENGTH &&
             message_index < SYSTEM_PROMPT_LENGTH - 1; index++) {
            character_value = system_record[index] & 0x7f;
            if (character_value == 26)
                break;
            system_prompt[message_index++] = (char)character_value;
        }
        if (index < CPM_RECORD_LENGTH)
            break;
    }
    system_prompt[message_index] = '\0';
    bdos(BDOS_CLOSE_FILE, (int)(intptr_t)system_fcb);
    bdos(BDOS_SET_DMA, CPM_DEFAULT_DMA);

    return chat_load_environment();
}

static int chat_show_help(void)
{
    printf("CHAT - chat for an Ollama server\n\n");
    printf("Usage: CHAT [-H]\n\n");
    printf("Set up the server from the USB console: Ctrl-] c, then 3.\n");
    printf("The wizard stores CHAT_SERVER_IP and lets you pick\n");
    printf("CHAT_MODEL, CHAT_MAX_TOKENS and CHAT_TEMPERATURE.\n\n");
    printf("Missing ENV values are seeded on first run.\n");
    fflush(stdout);
    return 0;
}

static int chat_load_environment(void)
{
    char val[ENV_VALUE_BUFFER_LENGTH];

    if (env_initialize() != 0)
        return -1;

    /* The firmware owns CHAT_SERVER_IP; the client only displays it. */
    env_get_value("CHAT_SERVER_IP", val, ENV_VALUE_BUFFER_LENGTH);
    strncpy(server_ip, val, sizeof(server_ip) - 1);
    server_ip[sizeof(server_ip) - 1] = '\0';

    if (env_get_value("CHAT_MODEL", val, ENV_VALUE_BUFFER_LENGTH) == 0 && val[0] != '\0')
        chat_store_model(val);
    else
        env_set_value("CHAT_MODEL", model_name);

    if (env_get_value("CHAT_MAX_TOKENS", val, ENV_VALUE_BUFFER_LENGTH) == 0 && val[0] != '\0')
        chat_store_max_tokens(val);
    else
        env_set_value("CHAT_MAX_TOKENS", max_tokens_value);

    if (env_get_value("CHAT_TEMPERATURE", val, ENV_VALUE_BUFFER_LENGTH) == 0 && val[0] != '\0') {
        chat_store_temperature(val);
    } else {
        env_set_value("CHAT_TEMPERATURE", temperature_value);
    }

    return 0;
}

static int chat_store_numeric_config(const char *value, char *destination, bool allow_decimal)
{
    int write_length;
    bool seen_decimal;
    char tmp[CONFIG_VALUE_LENGTH];

    write_length = 0;
    seen_decimal = false;
    for (int index = 0; value[index] != '\0'; index++) {
        if (value[index] >= '0' && value[index] <= '9') {
            if (write_length < CONFIG_VALUE_LENGTH - 1)
                tmp[write_length++] = value[index];
        } else if (allow_decimal && value[index] == '.' && !seen_decimal) {
            if (write_length < CONFIG_VALUE_LENGTH - 1)
                tmp[write_length++] = value[index];
            seen_decimal = true;
        } else {
            break;
        }
    }
    while (write_length > 0 && tmp[write_length - 1] == '.')
        write_length--;
    tmp[write_length] = '\0';
    if (write_length > 0)
        strcpy(destination, tmp);
    return 0;
}

static int chat_store_max_tokens(const char *value)
{
    return chat_store_numeric_config(value, max_tokens_value, false);
}

static int chat_store_temperature(const char *value)
{
    if (strcmp(value, "default") == 0) {
        temperature_value[0] = '\0';
        return 0;
    }
    return chat_store_numeric_config(value, temperature_value, true);
}

static int chat_store_model(const char *val)
{
    int write_length;
    int character_value;
    char tmp[MODEL_NAME_LENGTH];

    write_length = 0;
    for (int index = 0; val[index] != '\0'; index++) {
        character_value = val[index] & 0x7f;
        if ((character_value >= 'a' && character_value <= 'z') || (character_value >= 'A' && character_value <= 'Z') ||
            (character_value >= '0' && character_value <= '9') || character_value == '-' || character_value == '_' ||
            character_value == '.' || character_value == '/' || character_value == ':') {
            if (write_length < MODEL_NAME_LENGTH - 1)
                tmp[write_length++] = (char)character_value;
        } else {
            break;
        }
    }
    tmp[write_length] = '\0';
    if (write_length > 0)
        strcpy(model_name, tmp);
    return 0;
}

static int chat_show_commands(void)
{
    printf("Commands: /help (/?)  /history (/h)  /reset (/r)  /quit (/q)\n");
    return 0;
}

static bool chat_matches_command(const char *input, const char *full_command, const char *short_command)
{
    return strcmp(input, full_command) == 0 ||
           strcmp(input, full_command + 1) == 0 ||
           (short_command != NULL && strcmp(input, short_command) == 0);
}

static int chat_run_session(void)
{
    char input[USER_INPUT_LENGTH];

    console_clear_screen();
    printf("Chat for Ollama Server v%s\n", CHAT_VERSION);
    printf("============================\n\n");
    printf("Server IP:   %s\n", server_ip[0] ? server_ip : "not set");
    printf("Model:       %s\n", model_name);
    printf("Temperature: %s\n", temperature_value[0] ? temperature_value : "default");
    printf("Max tokens:  %s\n", max_tokens_value);
    printf("\n");
    printf("System (CHAT.SYS):\n%s\n\n", system_prompt);
    chat_show_commands();
    printf("\n");
    fflush(stdout);

    while (1) {
        console_set_color(ANSI_GREEN);
        printf("You: ");
        console_reset_color();
        fflush(stdout);

        chat_read_line(input, USER_INPUT_LENGTH);

        if (chat_matches_command(input, "/quit", "/q") ||
            chat_matches_command(input, "/exit", NULL))
            break;

        if (chat_matches_command(input, "/history", "/h")) {
            chat_show_history();
            continue;
        }
        if (chat_matches_command(input, "/reset", "/r")) {
            chat_clear_history();
            printf("\n");
            fflush(stdout);
            continue;
        }
        if (chat_matches_command(input, "/help", "/?") || strcmp(input, "?") == 0) {
            chat_show_commands();
            fflush(stdout);
            continue;
        }
        if (input[0] == '\0')
            continue;

        chat_add_message(MESSAGE_TYPE_USER, input);

        printf("\n");
        console_set_color(ANSI_CYAN);
        printf("Assistant:\n");
        console_reset_color();
        fflush(stdout);

        if (chat_send_request() < 0)
            chat_drop_failed_turn();

        printf("\n\n");
        fflush(stdout);
    }

    return 0;
}

static int chat_add_message(uint8_t type, const char *text)
{
    int message_index;
    int text_length;
    char *message_copy;

    if (message_count >= MESSAGE_HISTORY_LIMIT)
        chat_drop_oldest_message();

    text_length = (int)strlen(text);
    message_copy = malloc((size_t)text_length + 1);
    if (message_copy == NULL) {
        printf("[out of memory adding message]\n");
        fflush(stdout);
        return -1;
    }
    strcpy(message_copy, text);

    message_index = message_count;
    message_types[message_index] = type;
    message_texts[message_index] = message_copy;
    message_count++;
    return 0;
}

static int chat_drop_oldest_message(void)
{
    if (message_count <= 0)
        return -1;
    if (message_texts[0] != NULL)
        free(message_texts[0]);

    for (int index = 0; index < message_count - 1; index++) {
        message_types[index] = message_types[index + 1];
        message_texts[index] = message_texts[index + 1];
    }
    message_count--;
    message_types[message_count] = 0;
    message_texts[message_count] = NULL;
    return 0;
}

/* A turn that did not complete leaves no trace, so error text never becomes
 * model context and the user can simply retry. */
static void chat_drop_failed_turn(void)
{
    if (message_count == 0 || message_types[message_count - 1] != MESSAGE_TYPE_USER)
        return;
    message_count--;
    free(message_texts[message_count]);
    message_types[message_count] = 0;
    message_texts[message_count] = NULL;
}

static int chat_show_history(void)
{
    int history_memory;
    int free_memory;

    console_clear_screen();
    printf("=== Message History ===\n\n");

    console_set_color(ANSI_YELLOW);
    printf("System: ");
    chat_print_wrapped(system_prompt);
    printf("\n\n");
    console_reset_color();

    for (int index = 0; index < message_count; index++) {
        if (message_types[index] == MESSAGE_TYPE_USER) {
            console_set_color(ANSI_GREEN);
            printf("You: ");
        } else if (message_types[index] == MESSAGE_TYPE_ASSISTANT) {
            console_set_color(ANSI_CYAN);
            printf("Assistant: ");
        } else {
            printf("Unknown: ");
        }

        if (message_texts[index] != NULL)
            chat_print_wrapped(message_texts[index]);
        printf("\n");
        console_reset_color();
    }

    history_memory = chat_history_memory_used();
    free_memory = chat_largest_free_block();
    printf("Diag: msgs=%d  hist=%d  sys=%d  free~=%d\n",
            message_count, history_memory, (int)strlen(system_prompt) + 1, free_memory);
    printf("free~=largest alloc block, approximate\n\n");
    fflush(stdout);
    return 0;
}

static int chat_history_memory_used(void)
{
    int total;

    total = 0;
    for (int index = 0; index < message_count; index++) {
        if (message_texts[index] != NULL)
            total += (int)strlen(message_texts[index]) + 1;
    }
    return total;
}

static int chat_largest_free_block(void)
{
    int lower_bound;
    int upper_bound;
    int probe_size;
    char *probe_block;

    lower_bound = 0;
    upper_bound = 30000;
    while (lower_bound < upper_bound) {
        probe_size = (lower_bound + upper_bound + 1) / 2;
        probe_block = malloc((size_t)probe_size);
        if (probe_block != NULL) {
            free(probe_block);
            lower_bound = probe_size;
        } else {
            upper_bound = probe_size - 1;
        }
    }
    return lower_bound;
}

static int chat_clear_history(void)
{
    for (int index = 0; index < message_count; index++) {
        if (message_texts[index] != NULL)
            free(message_texts[index]);
        message_texts[index] = NULL;
        message_types[index] = 0;
    }
    message_count = 0;
    printf("\nMessage history cleared\n");
    fflush(stdout);
    return 0;
}

static int chat_send_request(void)
{
    int request_length;
    int response_length;
    int trimmed_messages;

    trimmed_messages = 0;
    request_length = json_generate_chat_request(system_prompt, message_types, message_texts,
                                                 message_count, request_buffer,
                                                 REQUEST_BUFFER_LENGTH);
    while (request_length < 0 && message_count > 0) {
        chat_drop_oldest_message();
        trimmed_messages++;
        request_length = json_generate_chat_request(system_prompt, message_types, message_texts,
                                 message_count, request_buffer,
                                 REQUEST_BUFFER_LENGTH);
    }

    if (request_length < 0) {
        printf("Error: JSON too large for buffer\n");
        fflush(stdout);
        return -1;
    }

    if (trimmed_messages > 0) {
        printf("[history trimmed: %d]\n", trimmed_messages);
        fflush(stdout);
    }

    if (svc_operation_send(SERVICE_GROUP_CHAT, 0, NULL, 0, NULL, 0) < 0 ||
        svc_operation_send(SERVICE_GROUP_CHAT, 2, NULL, 0, NULL, 0) < 0)
        return -1;
    for (int index = 0; index < request_length; ) {
        int count = request_length - index;
        if (count > 2047)
            count = 2047;
        if (svc_operation_send(SERVICE_GROUP_CHAT, 1, request_buffer + index, count, NULL, 0) < 0)
            return -1;
        index += count;
    }
    if (svc_operation_send(SERVICE_GROUP_CHAT, 3, NULL, 0, NULL, 0) < 0)
        return -1;

    response_length = chat_receive_response(response_buffer, ASSISTANT_RESPONSE_LENGTH, true);
    if (response_failed) {
        if (response_length > 0 && response_buffer[response_length - 1] != '\n')
            printf("\n");
        fflush(stdout);
        return -1;
    }
    if (response_length > 0) {
        chat_add_message(MESSAGE_TYPE_ASSISTANT, response_buffer);
        if (response_buffer[response_length - 1] != '\n')
            printf("\n");
        if (response_truncated)
            printf("[response truncated]\n");
    } else {
        printf("No response received\n");
        fflush(stdout);
        return -1;
    }
    fflush(stdout);
    return 0;
}

static int chat_receive_response(char *buffer, int bufsize, bool echo)
{
    int status;
    unsigned char chunk[259];
    unsigned char maximum[2];
    int chunk_length;
    int chunk_count;
    int chunk_index;
    uint8_t character_value;
    int pos;
    int pending_newlines;
    int buffered_echo_count;

    pos = 0;
    pending_newlines = 0;
    buffered_echo_count = 0;
    response_truncated = false;
    response_failed = false;
    buffer[0] = '\0';

    if (echo)
        wrap_reset();

    /* Each read returns the stream status, so the loop polls without a
       separate status call or sleep; timer 1 bounds idle time. */
    maximum[0] = 0;
    maximum[1] = 1;
    svc_start_timer(1, CHAT_IDLE_TIMEOUT_MS);
    while (pos < bufsize - 1) {
        chunk_length = svc_operation_send(SERVICE_GROUP_CHAT, 5, maximum, 2, chunk, sizeof(chunk));
        if (chunk_length < 3)
            return -1;
        chunk_count = chunk[1] | ((unsigned)chunk[2] << 8);
        if (chunk_count > 256 || chunk_length != chunk_count + 3) {
            printf("Error: malformed chat chunk\n");
            return -1;
        }
        status = chunk[0];
        for (chunk_index = 0; chunk_index < chunk_count &&
             pos < bufsize - 1; chunk_index++) {
            character_value = chunk[chunk_index + 3] & 0x7f;

            if (character_value == '\r')
                continue;
            if (character_value == '\n') {
                pending_newlines++;
                continue;
            }

            if (pending_newlines > 0) {
                if (pending_newlines == 1) {
                    if (pos > 0 && buffer[pos - 1] != ' ' && character_value != ' ' &&
                        pos < bufsize - 1) {
                        buffer[pos++] = ' ';
                        if (echo)
                            wrap_write_char(' ');
                    }
                } else {
                    if (pos > 0 && buffer[pos - 1] != '\n' && pos < bufsize - 1) {
                        buffer[pos++] = '\n';
                        if (echo)
                            wrap_write_char('\n');
                    }
                    if (pos < bufsize - 1) {
                        buffer[pos++] = '\n';
                        if (echo)
                            wrap_write_char('\n');
                    }
                }
                pending_newlines = 0;
            }

            if (pos >= bufsize - 1) {
                response_truncated = true;
                break;
            }

            buffer[pos++] = (char)character_value;
            if (echo) {
                wrap_write_char(character_value);
                buffered_echo_count++;
                if (buffered_echo_count >= 96) {
                    fflush(stdout);
                    buffered_echo_count = 0;
                }
            }
        }
        if (pos >= bufsize - 1)
            response_truncated = true;
        if (chunk_count > 0) {
            svc_start_timer(1, CHAT_IDLE_TIMEOUT_MS);
        } else if (status == CHAT_STATUS_EOF || status == CHAT_STATUS_FAILED) {
            response_failed = status == CHAT_STATUS_FAILED;
            break;
        } else {
            if (echo && buffered_echo_count > 0) {
                fflush(stdout);
                buffered_echo_count = 0;
            }
            if (!svc_timer_active(1))
                break;
        }
    }

    if (echo) {
        wrap_flush_word();
        fflush(stdout);
    }
    buffer[pos] = '\0';
    return pos;
}

static int chat_read_line(char *buf, int max)
{
    int pos;
    int character_value;

    pos = 0;
    while (1) {
        character_value = console_read_char() & 0x7f;
        if (character_value == '\r' || character_value == '\n') {
            console_write_char('\n');
            break;
        }
        if (character_value == 8 || character_value == 127) {
            if (pos > 0) {
                pos--;
                console_write_char(' ');
                console_write_char(8);
            } else {
                console_write_char(' ');
            }
            fflush(stdout);
            continue;
        }
        if (character_value == 21) {
            while (pos > 0) {
                console_write_char(8);
                console_write_char(' ');
                console_write_char(8);
                pos--;
            }
            fflush(stdout);
            continue;
        }
        if (character_value >= ' ' && character_value < 127 && pos < max - 1)
            buf[pos++] = (char)character_value;
    }
    buf[pos] = '\0';
    fflush(stdout);
    return pos;
}

static int chat_print_wrapped(const char *text)
{
    uint8_t character_value;

    wrap_reset();
    while ((character_value = *text & 0x7f) != 0) {
        wrap_write_char(character_value);
        text++;
    }
    wrap_flush_word();
    return 0;
}

static int wrap_reset(void)
{
    wrap_column = 0;
    wrap_soft_break = false;
    wrap_word_length = 0;
    return 0;
}

static int wrap_flush_word(void)
{
    if (wrap_word_length == 0)
        return 0;

    if (wrap_column > 0 && wrap_word_length <= WRAP_LINE_WIDTH && wrap_column + wrap_word_length > WRAP_LINE_WIDTH) {
        console_write_char('\r');
        console_write_char('\n');
        wrap_column = 0;
        wrap_soft_break = false;
    }

    for (int index = 0; index < wrap_word_length; index++) {
        console_write_char(wrap_word_buffer[index]);
        wrap_column++;
        if (wrap_column >= WRAP_LINE_WIDTH) {
            console_write_char('\r');
            console_write_char('\n');
            wrap_column = 0;
            wrap_soft_break = true;
        } else {
            wrap_soft_break = false;
        }
    }
    wrap_word_length = 0;
    return 0;
}

static int wrap_write_char(int character_value)
{
    character_value &= 0x7f;
    if (character_value == '\n') {
        wrap_flush_word();
        if (wrap_column == 0 && wrap_soft_break) {
            wrap_soft_break = false;
            return 0;
        }
        console_write_char('\r');
        console_write_char('\n');
        wrap_column = 0;
        wrap_soft_break = false;
        return 0;
    }
    if (character_value == '\r')
        return 0;
    if (character_value == ' ' || character_value == '\t') {
        wrap_flush_word();
        if (wrap_column == 0) {
            wrap_soft_break = false;
            return 0;
        }
        if (wrap_column >= WRAP_LINE_WIDTH) {
            console_write_char('\r');
            console_write_char('\n');
            wrap_column = 0;
            wrap_soft_break = false;
            return 0;
        }
        console_write_char(character_value);
        wrap_column++;
        if (wrap_column >= WRAP_LINE_WIDTH) {
            console_write_char('\r');
            console_write_char('\n');
            wrap_column = 0;
            wrap_soft_break = true;
        } else {
            wrap_soft_break = false;
        }
        return 0;
    }

    if (wrap_word_length >= WRAP_WORD_BUFFER_SIZE - 1)
        wrap_flush_word();
    wrap_word_buffer[wrap_word_length++] = (char)character_value;
    return 0;
}

int main(int argc, char *argv[])
{
    install_console_buffer();

    if (argc > 1) {
        if (strcmp(argv[1], "-H") == 0 || strcmp(argv[1], "-h") == 0 ||
            strcmp(argv[1], "/?") == 0)
            return chat_show_help();
    }

    console_clear_screen();
    if (chat_initialize() < 0) {
        printf("Error: failed to initialize\n");
        fflush(stdout);
        return 1;
    }
    if (chat_load_system_prompt() < 0)
        return 1;

    chat_run_session();
    fflush(stdout);
    return 0;
}
