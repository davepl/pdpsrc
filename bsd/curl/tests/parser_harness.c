/* Local parser harness: no sockets, files, or external services are opened.
 * Build on a modern host. Including the client exposes its pure parsers;
 * the stress count is selected explicitly through argv.
 */
#define main curl_program_main
#include "../curl.c"
#undef main

struct guarded_fields {
    unsigned char a[16];
    char scheme[8];
    unsigned char b[16];
    char user[64];
    unsigned char c[16];
    char pass[64];
    unsigned char d[16];
    char host[128];
    unsigned char e[16];
    char path[512];
    unsigned char f[16];
};

static unsigned long random_state = 0x42f0e1abUL;

static unsigned long next_random()
{
    random_state = (random_state * 1664525UL + 1013904223UL) & 0xffffffffUL;
    return random_state;
}

static void require(condition, message)
int condition; char *message;
{
    if (!condition) {
        fprintf(stderr, "parser invariant failed: %s\n", message);
        exit(2);
    }
}

static void check_guard(p)
unsigned char *p;
{
    int i;

    for (i = 0; i < 16; i++)
        require(p[i] == 0xa5, "destination guard changed");
}

static void check_url(input)
char *input;
{
    struct guarded_fields fields, again;
    char original[4096], canonical[1024];
    unsigned int port = 0, port2 = 0;
    int result;

    strcpy(original, input);
    memset((char *)&fields, 0xa5, sizeof(fields));
    result = parse_url(input, fields.scheme, sizeof(fields.scheme),
        fields.user, sizeof(fields.user), fields.pass, sizeof(fields.pass),
        fields.host, sizeof(fields.host), &port, fields.path,
        sizeof(fields.path));
    check_guard(fields.a);
    check_guard(fields.b);
    check_guard(fields.c);
    check_guard(fields.d);
    check_guard(fields.e);
    check_guard(fields.f);
    require(!strcmp(original, input), "URL parser modified input");
    if (result)
        return;
    require(memchr(fields.scheme, 0, sizeof(fields.scheme)) != NULL,
        "scheme is unterminated");
    require(memchr(fields.user, 0, sizeof(fields.user)) != NULL,
        "username is unterminated");
    require(memchr(fields.pass, 0, sizeof(fields.pass)) != NULL,
        "password is unterminated");
    require(memchr(fields.host, 0, sizeof(fields.host)) != NULL,
        "host is unterminated");
    require(memchr(fields.path, 0, sizeof(fields.path)) != NULL,
        "path is unterminated");
    require(fields.host[0] && fields.path[0] == '/' && port > 0 &&
        port <= 65535U, "invalid successful URL components");
    require(!strchr(fields.path, '#'), "fragment leaked into target");
    require(!strcmp(fields.scheme, "http") || !strcmp(fields.scheme, "ftp") ||
        !strcmp(fields.scheme, "https"), "unsupported successful scheme");
    snprintf(canonical, sizeof(canonical), "%s://%s:%u%s",
        fields.scheme, fields.host, port, fields.path);
    require(!parse_url(canonical, again.scheme, sizeof(again.scheme),
        again.user, sizeof(again.user), again.pass, sizeof(again.pass),
        again.host, sizeof(again.host), &port2, again.path,
        sizeof(again.path)), "canonical URL failed to parse");
    require(!strcmp(fields.scheme, again.scheme) &&
        !strcmp(fields.host, again.host) && !strcmp(fields.path, again.path) &&
        port == port2, "canonical URL changed its destination");
}

static void check_decode(input)
char *input;
{
    unsigned char guarded[160];
    char original[4096], in_place[4096], *output;
    int size, result, same, i;

    strcpy(original, input);
    strcpy(in_place, input);
    memset(guarded, 0xa5, sizeof(guarded));
    size = 1 + next_random() % 128;
    output = (char *)guarded + 16;
    result = url_decode(input, output, size);
    check_guard(guarded);
    check_guard(guarded + 16 + size);
    require(!strcmp(original, input), "decoder modified separate input");
    same = url_decode(in_place, in_place, size);
    require((result == 0) == (same == 0), "in-place decode status differs");
    if (result)
        return;
    require(memchr(output, 0, size) != NULL, "decoded result is unterminated");
    require(!strcmp(output, in_place), "in-place decoded result differs");
    for (i = 0; output[i]; i++)
        require((unsigned char)output[i] >= 32 && output[i] != 127,
            "decoded control byte accepted");
}

static void check_number(input)
char *input;
{
    char *p;
    long value, expected;
    int valid = input[0] != 0;

    for (p = input; *p; p++)
        if (*p < '0' || *p > '9')
            valid = 0;
    errno = 0;
    expected = strtol(input, &p, 10);
    if (!valid || errno == ERANGE)
        expected = -1;
    value = parse_num(input);
    require(value == expected, "decimal parser differs from checked strtol");
}

static void stress(count)
unsigned long count;
{
    static char alphabet[] =
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"
        ":/@%?#._-+;[]\\!$&'()*= ";
    static char *schemes[] = { "http://", "ftp://", "https://", "HTTP://" };
    static char *numbers[] = { "", "0", "00", "1", "2147483647",
        "2147483648", "4294967295", "9223372036854775807",
        "9223372036854775808", "-1", "+1", "1x", " 1",
        "999999999999999999999999999999" };
    char input[4096], digits[80];
    unsigned long round;
    int i, size, prefix;

    for (i = 0; i < (int)(sizeof(numbers) / sizeof(numbers[0])); i++)
        check_number(numbers[i]);
    for (size = 0; size <= 80; size++) {
        strcpy(input, "http://");
        for (i = 0; i < size; i++)
            strcat(input, "%41");
        strcat(input, ":");
        for (i = 0; i < size; i++)
            strcat(input, "%ff");
        strcat(input, "@example:65535/file?q=@value#fragment");
        check_url(input);
    }
    for (round = 0; round < count; round++) {
        size = next_random() % 2048;
        prefix = 0;
        if ((round & 3) != 0) {
            strcpy(input, schemes[next_random() % 4]);
            prefix = strlen(input);
        }
        for (i = prefix; i < size + prefix; i++) {
            if ((round & 7) == 0)
                input[i] = (char)(1 + next_random() % 255);
            else
                input[i] = alphabet[next_random() % (sizeof(alphabet) - 1)];
        }
        input[i] = 0;
        check_url(input);
        check_decode(input);
        /* Add valid structured URLs and decoder boundary cases, rather
         * than allowing every random case to fail at the scheme check. */
        size = next_random() % 700;
        strcpy(input, "http://name%40x:pass%3Aword@localhost:65535/");
        prefix = strlen(input);
        for (i = 0; i < size; i++)
            input[prefix + i] = "ab.%2f/@?"[next_random() % 9];
        input[prefix + size] = 0;
        check_url(input);
        size = next_random() % 70;
        for (i = 0; i < size; i++)
            digits[i] = '0' + next_random() % 10;
        digits[size] = 0;
        check_number(digits);
        if (size) {
            digits[next_random() % size] = 'x';
            check_number(digits);
        }
    }
    puts("parser stress passed");
}

int main(argc, argv)
int argc; char **argv;
{
    char line[2048], result[1024];
    size_t size;

    if (argc == 3 && !strcmp(argv[1], "stress")) {
        stress(strtoul(argv[2], NULL, 10));
        return 0;
    }
    if (argc != 2 || (strcmp(argv[1], "normalize") &&
            strcmp(argv[1], "resolve")))
        return 2;
    while (fgets(line, sizeof(line), stdin)) {
        size = strlen(line);
        if (!size || line[size - 1] != '\n')
            return 2;
        line[--size] = 0;
        if (!strcmp(argv[1], "normalize")) {
            if (size >= sizeof(result) || line[0] != '/')
                return 2;
            strcpy(result, line);
            normalize_path(result);
        } else {
            if (size >= sizeof(locbuf))
                return 2;
            strcpy(locbuf, line);
            redirect_url(result, sizeof(result), "a", 80, "/b/c/d;p?q");
        }
        puts(result);
    }
    return ferror(stdin) ? 2 : 0;
}
