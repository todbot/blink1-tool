/*
 *
 * blink1-tiny-server -- a small cross-platform REST/JSON server for
 *                       controlling a blink(1) device
 *
 * 2012-2026, Tod Kurt, https://todbot.com/blog/ , https://thingm.com/
 *
 * Example supported URLs:
 *
 *  localhost:8934/blink1/on
 *  localhost:8934/blink1/off
 *  localhost:8934/blink1/red
 *  localhost:8934/blink1/green
 *  localhost:8934/blink1/blue
 *  localhost:8934/blink1/blink?rgb=%23ff0ff&time=1.0&count=3
 *  localhost:8934/blink1/fadeToRGB?rgb=%23ff00ff&time=1.0
 *  localhost:8934/blink1/patterns
 *  localhost:8934/blink1/pattern/add?pname=todtest&pattern=3,%23FF00FF,0.5,0,%23000000,0.5,0
 *  localhost:8934/blink1/pattern/del?pname=todtest
 *
 */

#include <ctype.h>     // for toupper(), isalnum()
#include <getopt.h>    // for getopt_long_only()
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "mongoose.h"  // HTTP server
#include "parson.h"    // JSON build and parse

#ifdef _WIN32
#undef snprintf  // Mongoose makes it _snprintf, which may not NUL-terminate
#endif

#include "blink1-lib.h"
#include "blink1-lib-patterns.h"

// normally this is obtained from git tags and filled out by the Makefile
#ifndef BLINK1_VERSION
#define BLINK1_VERSION "v0.0"
#endif

const char* blink1_server_name = "blink1-tiny-server";
const char* blink1_server_version = BLINK1_VERSION;

static bool show_html = true;
static bool enable_logging = false;

static char http_listen_host[120] = "localhost";  // or 0.0.0.0 for any
static int http_listen_port = 8934;               // was 8000
static char http_listen_url[100];                 // will be "http://localhost:8934"

typedef struct cache_info_ {
    blink1_device* dev;  // device, if opened, NULL otherwise
    int64_t atime;  // time last used
} cache_info;

static int64_t idle_atime = 1000  /* milliseconds */;
static const uint16_t default_fade_millis = 200;
static const uint32_t blocking_millis_max = 10000; // server is single-threaded
static cache_info cache_infos[cache_max];

// what was last sent to each blink(1)
typedef struct dev_state_ {
    char serial[serialstrmax];
    rgb_t rgb[2];     // top & bottom LEDs
    bool pattern;     // last sent a pattern, so must ask blink(1) its color
    char pname[100];  // name of that pattern, if any
} dev_state;

static dev_state dev_states[cache_max+1];  // first one is for no blink(1)

static const char* cors_headers =
    "Access-Control-Allow-Origin: *\r\n"
    "Access-Control-Allow-Headers: Origin, X-Requested-With, Content-Type, Accept\r\n";

static char patterns_json_fname[120]; // file of color patterns, like "patterns-example.json"

JSON_Value* json_patterns_obj_val;
JSON_Object* json_patterns_obj;

typedef struct _url_info {
    char url[100];  char desc[100];
} url_info;

static const url_info supported_urls[]
= {
    {"/blink1/",              "Same as /blink1/id"},
    {"/blink1/id",            "Get blink1 serial number, list all found blink1 serials"},
    {"/blink1/on",            "Turn blink(1) full bright white"},
    {"/blink1/off",           "Turn blink(1) dark"},
    {"/blink1/red",           "Turn blink(1) solid red"},
    {"/blink1/green",         "Turn blink(1) solid green"},
    {"/blink1/blue",          "Turn blink(1) solid blue"},
    {"/blink1/cyan",          "Turn blink(1) solid cyan"},
    {"/blink1/yellow",        "Turn blink(1) solid yellow"},
    {"/blink1/magenta",       "Turn blink(1) solid magenta"},
    {"/blink1/fadeToRGB",     "Turn blink(1) specified RGB color by 'rgb' arg"},
    {"/blink1/lastColor",     "Return the last rgb color sent to blink(1)"},
    {"/blink1/blink",         "Blink the blink(1) a specified 'rgb' color"},
    {"/blink1/patterns",      "List available patterns"},
    {"/blink1/pattern/play",  "Play color pattern specified by 'pname' or 'pattern' arg"},
    {"/blink1/pattern/stop",  "Stop color pattern playing"},
    {"/blink1/pattern/add",   "Add a color pattern to the server in-memory list"},
    {"/blink1/pattern/del",   "Delete a color pattern from the server in-memory list"},
    {"/blink1/random",        "turn the blink(1) a random color"},
    {"/blink1/servertickle/on","Enable servertickle, uses 'millis' or 'time' arg"},
    {"/blink1/servertickle/off","Disable servertickle"}
};

void usage()
{
    fprintf(stderr,
"Usage: \n"
"  %s [options]\n"
"where [options] can be:\n"
"  --port port, -p port       port to listen on (default %d)\n"
"  --host host, -H host       host to listen on ('127.0.0.1' or '0.0.0.0')\n"
"  --no-html                  do not serve static HTML help\n"
"  --logging, -l              log accesses to stdout\n"
"  --patternsjson <fn>, -j <fn>  filepath to JSON color pattern list, see patterns-example.json\n"
"  --quiet, -q                quiet non-logging messages (useful with --logging)\n"            
"  --version                  version of this program\n"
"  --help, -h                 this help page\n"
"\n",
        blink1_server_name, http_listen_port);

    fprintf(stderr,
"Supported URIs:\n");
    for( size_t i=0; i< sizeof(supported_urls)/sizeof(url_info); i++ ) {
        fprintf(stderr,"  %s -- %s\n", supported_urls[i].url, supported_urls[i].desc);
    }
    fprintf(stderr,"\n");
    fprintf(stderr,
"Supported query arguments: (not all urls support all args)\n"
"  'rgb'    -- hex RGB color code. e.g. 'rgb=FF9900' or 'rgb=%%23FF9900\n"
"  'time'   -- time in seconds to fade or blink, e.g. 'time=0.5' \n"
"  'millis' -- milliseconds to fade or blink, e.g. 'millis=500'\n"
"  'bright' -- brightness, 1-255, 0=full e.g. half-bright 'bright=127'\n"
"  'ledn'   -- which LED to set. 0=all/1=top/2=bot, e.g. 'ledn=0'\n"
"  'id' or 'blink1_id' -- which blink(1) to set, can be index or blink1 serialnum\n"
"  'count'  -- number of times to blink or repeat, for /blink1/blink, e.g. 'count=3'\n"
"  'pattern'-- color pattern string (e.g. '3,00ffff,0.2,0,000000,0.2,0')\n"
"  'pname'  -- color pattern name from pattern list (e.g. 'red flash') \n"
"\n"
"Examples: \n"
"  /blink1/blue?bright=127 -- set blink1 blue, at half-intensity \n"
"  /blink1/fadeToRGB?rgb=FF00FF&millis=500 -- fade to purple over 500ms\n"
"  /blink1/pattern/play?pattern=3,00ffff,0.2,0,000000,0.2,0 -- blink cyan 3 times\n"
"  /blink1/servertickle?on=1&millis=5000 -- turn servertickle on with 5 sec timer\n"
"  /blink1/green?id=1 -- turn 2nd blink(1) green\n"
"\n"
        );
}

void cache_flush(int idle_threshold_millis);

blink1_device* cache_getDeviceById(uint32_t id)
{
    int i = blink1_getCacheIndexById(id);
    blink1_device* dev=NULL;
    if( i>=0 ) {
        dev = cache_infos[i].dev;
    }
    else {  // serial number we've not seen yet
        cache_flush(0);
        blink1_enumerate();
    }
    // printf("cache_getDeviceById: %p from %d at %d\n", dev, id, i);
    if( !dev ) {
        dev = blink1_openById(id);
        if( !dev ) {
            cache_flush(0);
            blink1_enumerate();
            dev = blink1_openById(id);
            if( !dev ) {
                return NULL;
            }
        }
        i = blink1_getCacheIndexByDev(dev);
        // printf("cache_getDeviceById: %p to %d \n", dev, i);
        if( i>=0 ) {
            cache_infos[i].dev = dev;
        }
    }
    // printf("cache_getDeviceById: return %p\n", dev);
    return dev;
}

#define cache_return(dev) { cache_return_internal(dev); dev=NULL; }

void cache_return_internal( blink1_device* dev )
{
    int i = blink1_getCacheIndexByDev(dev);
    // printf("cache_return_internal: %p at %d\n", dev, i);
    if( i>=0 ) {
        cache_infos[i].atime = mg_millis();
    }
    else {
        blink1_close(dev);
    }
}

void cache_flush(int idle_threshold_millis)
{
    int64_t deadline = mg_millis() - idle_threshold_millis;
    int count = blink1_getCachedCount();
    for( int i=0; i< count; i++ ) {
        if( cache_infos[i].dev && cache_infos[i].atime <= deadline ) {
            // printf("DEBUG cache_flush: id=%d handle=%p atime=%lld\n", i, cache_infos[i].dev, cache_infos[i].atime);
            blink1_close(cache_infos[i].dev);
            cache_infos[i].dev = NULL;
            cache_infos[i].atime = 0;
        }
    }
}

static void clamp_blocking(uint16_t* millis, uint8_t* count)
{
    if( *millis > blocking_millis_max ) { *millis = blocking_millis_max; }
    if( (uint32_t)*count * *millis > blocking_millis_max ) {
        *count = blocking_millis_max / *millis;
    }
}

// convert to number that fits, instead of wrapping around
static uint16_t clamp_num(double num, uint16_t max)
{
    if( !(num > 0) ) { return 0; }  // also catches NaN
    return (num > max) ? max : num;
}

static dev_state* get_dev_state(blink1_device* dev)
{
    const char* serial = dev ? blink1_getSerialForDev(dev) : NULL;
    if( !serial ) { return &dev_states[0]; }
    for( int i=1; i<cache_max+1; i++ ) {
        dev_state* st = &dev_states[i];
        if( st->serial[0] == 0 ) {
            snprintf(st->serial, sizeof(st->serial), "%s", serial);
        }
        if( strcmp(st->serial, serial) == 0 ) { return st; }
    }
    return &dev_states[0];
}

static uint8_t undo_degamma(uint8_t val)
{
    int n = 0;
    while( n < 255 && blink1_degamma(n) < val ) { n++; }
    return n;
}

// patterns play on the blink(1), so only it knows what color it is
static void update_pattern_color(blink1_device* dev)
{
    dev_state* st = get_dev_state(dev);
    if( !dev || !st->pattern ) { return; }
    for( int i=0; i<2; i++ ) {
        uint16_t msecs;
        rgb_t c;
        if( blink1_readRGB(dev, &msecs, &c.r, &c.g, &c.b, i+1) != -1 ) {
            st->rgb[i].r = undo_degamma(c.r);
            st->rgb[i].g = undo_degamma(c.g);
            st->rgb[i].b = undo_degamma(c.b);
        }
    }
}

static void set_last_color(blink1_device* dev, rgb_t rgb, uint8_t ledn)
{
    update_pattern_color(dev);  // in case only one LED is changing
    dev_state* st = get_dev_state(dev);
    if( ledn==0 || ledn==1 ) { st->rgb[0] = rgb; }
    if( ledn==0 || ledn==2 ) { st->rgb[1] = rgb; }
    st->pattern = false;
}

static void set_last_pattern(blink1_device* dev, const char* pname)
{
    dev_state* st = get_dev_state(dev);
    st->pattern = true;
    snprintf(st->pname, sizeof(st->pname), "%s", pname);
}

static bool stop_pattern(uint32_t id)
{
    blink1_device* dev = cache_getDeviceById(id);
    if( !dev ) { return false; }
    blink1_playloop(dev, 0 /*play/pause*/, 0/*startpos*/, 0/*endpos*/, 0/*count*/);
    cache_return(dev);
    return true;
}

// returns true if any blink(1)s
static bool stop_all_patterns(void)
{
    bool found = false;
    cache_flush(0);
    int count = blink1_enumerate();
    for( int i=0; i<count; i++ ) {
        if( stop_pattern(i) ) { found = true; }
    }
    return found;
}

// returns 0 on success, otherwise adds error to status
int blink1_do_color(rgb_t rgb, uint32_t millis, uint32_t id,
                    uint8_t ledn, uint8_t bright, char* status)
{
    blink1_device* dev = cache_getDeviceById(id);
    set_last_color(dev, rgb, ledn);
    if( !dev ) {
        sprintf(status+strlen(status), ": error: no blink1 found");
        return -1;
    }
    
    blink1_adjustBrightness( bright, &rgb.r, &rgb.g, &rgb.b);
    if( millis==0 ) { millis = default_fade_millis; }
    int rc = blink1_fadeToRGBN( dev, millis, rgb.r,rgb.g,rgb.b, ledn );
    if( rc == -1 ) {
        fprintf(stderr, "error, couldn't fadeToRGB on blink1\n");
        sprintf(status+strlen(status), ": error, couldn't fadeToRGB on blink1");
    }
    cache_return(dev);
    return (rc == -1) ? -1 : 0;
}

static void json_add_serialnums(JSON_Object* obj)
{
    if( blink1_getCachedCount() == 0 ) { blink1_enumerate(); }
    JSON_Value* arr_val = json_value_init_array();
    for( int i=0; i < blink1_getCachedCount(); i++ ) {
        char serial[serialstrmax];
        snprintf(serial, sizeof(serial), "%s", blink1_getCachedSerial(i));
        for( char* p = serial; *p; p++ ) { *p = toupper((unsigned char)*p); }
        json_array_append_string(json_array(arr_val), serial);
    }
    json_object_set_value(obj, "blink1_serialnums", arr_val);
}

// make pattern id from its name, e.g. "red flash" -> "redflash"
static void make_pattern_id(const char* name, char* id, size_t len)
{
    size_t n = 0;
    for( ; *name && n < len-1; name++ ) {
        unsigned char ch = *name;
        if( isalnum(ch) || ch == '_' ) { id[n++] = tolower(ch); }
    }
    id[n] = 0;
    if( n == 0 ) { snprintf(id, len, "pattern"); }
}

// find pattern by its name or id, returns its name or NULL
static const char* find_pattern(const char* name)
{
    size_t count = json_object_get_count(json_patterns_obj);
    for( size_t i=0; i<count; i++ ) {
        const char* key = json_object_get_name(json_patterns_obj, i);
        if( strcmp(key, name) == 0 ) { return key; }
    }
    for( size_t i=0; i<count; i++ ) {
        const char* key = json_object_get_name(json_patterns_obj, i);
        char id[100];
        make_pattern_id(key, id, sizeof(id));
        if( strcmp(id, name) == 0 ) { return key; }
    }
    return NULL;
}

static bool is_pattern_builtin(const char* name)
{
    const char* pattstr = json_object_get_string(json_patterns_obj, name);
    const char* builtin = blink1_pattern_find(name);
    return pattstr && builtin && strcmp(pattstr, builtin) == 0;
}

static bool is_pattern_playing(const char* name)
{
    for( int i=1; i<cache_max+1 && dev_states[i].serial[0]; i++ ) {
        dev_state* st = &dev_states[i];
        if( !st->pattern || strcmp(st->pname, name) != 0 ) { continue; }
        blink1_device* dev = cache_getDeviceById(strtoul(st->serial, NULL, 16));
        if( dev ) {
            uint8_t playing=0, start, end, count, pos;
            blink1_readPlayState(dev, &playing, &start, &end, &count, &pos);
            cache_return(dev);
            if( playing ) { return true; }
        }
    }
    return false;
}

static JSON_Value* pattern_to_json(const char* name)
{
    const char* pattstr = json_object_get_string(json_patterns_obj, name);
    char id[100];
    make_pattern_id(name, id, sizeof(id));
    JSON_Value* val = json_value_init_object();
    JSON_Object* obj = json_object(val);
    json_object_set_string(obj, "name", name);
    json_object_set_string(obj, "id", id);
    json_object_set_string(obj, "pattern", pattstr);
    json_object_set_number(obj, "repeats", pattstr ? atoi(pattstr) : 0);
    json_object_set_boolean(obj, "playing", is_pattern_playing(name));
    if( is_pattern_builtin(name) ) {
        json_object_set_boolean(obj, "locked", true);
    }
    return val;
}

// like json_object_remove(), but keeps patterns in order
static void delete_pattern(const char* name)
{
    JSON_Value* new_val = json_value_init_object();
    size_t count = json_object_get_count(json_patterns_obj);
    for( size_t i=0; i<count; i++ ) {
        const char* key = json_object_get_name(json_patterns_obj, i);
        if( strcmp(key, name) != 0 ) {
            json_object_set_value(json_object(new_val), key,
                json_value_deep_copy(json_object_get_value_at(json_patterns_obj, i)));
        }
    }
    json_value_free(json_patterns_obj_val);  // also frees 'name', if from find_pattern()
    json_patterns_obj_val = new_val;
    json_patterns_obj = json_object(new_val);
}


// Log HTTP requests in Common Log Format, enabled with "--logging"
static void log_access(struct mg_connection *c, char* uri_str, int resp_code) {
    //CLF format: 127.0.0.1 - frank [10/Oct/2000:13:55:36 -0700] "GET /apache_pb.gif HTTP/1.0" 200 2326
    time_t rawtime;
    time( &rawtime );
    char date_str[100];
    strftime(date_str, sizeof(date_str), "%d/%b/%Y:%H:%M:%S %z", localtime(&rawtime));
    char ip_str[20];
    mg_snprintf(ip_str, 20, "%d.%d.%d.%d", c->rem.addr.ip[0],c->rem.addr.ip[1],c->rem.addr.ip[2],c->rem.addr.ip[3] );
    printf("%s - [%s] \"%s %s HTTP/1.1\" %d %d\n", ip_str, date_str, "GET", uri_str, resp_code, 0 ); // can't get response length I guess
}


static void ev_handler(struct mg_connection *c, int ev, void *ev_data)
{
    if(ev != MG_EV_HTTP_MSG) {
        return;
    }

    struct mg_http_message *hm = (struct mg_http_message *) ev_data;

    if( mg_strcmp(hm->method, mg_str("OPTIONS")) == 0 ) {  // CORS preflight
        mg_http_reply(c, 200, cors_headers, "");
        return;
    }

    uint32_t id=0;
    uint8_t ledn=0, bright=0;
    char status[1000] = "";
    char uri_str[1000] = "";
    char tmpstr[1000] = "";
    char pattstr[1000] = "";
    char pnamestr[1000] = "";
    char rgbstr[100] = "";
    bool rgb_ok = false;
    bool id_given = false;

    uint16_t millis = 0;
    rgb_t rgb = {0,0,0}; // for parsecolor
    uint8_t count = 0;
    int resp_code = 404;  // no found by default

    JSON_Value *json_root_val = json_value_init_object();
    JSON_Object *json_root_obj = json_value_get_object(json_root_val);

    struct mg_str uri = hm->uri;
    struct mg_str* querystr = &hm->query;

    mg_snprintf(uri_str, sizeof(uri_str), "%.*s", (int)uri.len, uri.buf); // uri.buf isn't NUL-terminated

    // handle parsing all possible query args
    if( mg_http_get_var(querystr, "millis", tmpstr, sizeof(tmpstr)) > 0 ) {
        millis = clamp_num(strtod(tmpstr,NULL), UINT16_MAX);
        json_object_set_number(json_root_obj, "millis", millis);
    }
    if( mg_http_get_var(querystr, "time", tmpstr, sizeof(tmpstr)) > 0 ) {
        millis = clamp_num(1000 * strtod(tmpstr,NULL) + 0.5, UINT16_MAX);
        json_object_set_number(json_root_obj, "millis", millis);
    }
    if( mg_http_get_var(querystr, "rgb", tmpstr, sizeof(tmpstr)) > 0 ) {
        // "200" is a short hex color here, but decimal to parsecolor()
        bool short_hex = strlen(tmpstr)==3 && strspn(tmpstr, "0123456789abcdefABCDEF")==3;
        snprintf(rgbstr, sizeof(rgbstr), "%s%s", short_hex ? "#":"", tmpstr);
        rgb_ok = parsecolor( &rgb, rgbstr) == 0;
        if( !rgb_ok ) { rgb = (rgb_t){0,0,0}; }
    }
    if( mg_http_get_var(querystr, "count", tmpstr, sizeof(tmpstr)) > 0 ) {
        count = clamp_num(strtod(tmpstr,NULL), UINT8_MAX);
        json_object_set_number(json_root_obj, "count", count);
    }
    if( mg_http_get_var(querystr, "id", tmpstr, sizeof(tmpstr)) > 0 ) {
        id_given = true;
        char* pch;
        pch = strtok(tmpstr, " ,");
        if( pch != NULL ) {
            int base = (strlen(pch)==8) ? 16:0;
            id = strtol(pch,NULL,base);
        }
    }
    if( mg_http_get_var(querystr, "blink1_id", tmpstr, sizeof(tmpstr)) > 0 ) {
        id_given = true;
        char* pch;
        pch = strtok(tmpstr, " ,");
        if( pch != NULL ) {
            int base = (strlen(pch)==8) ? 16:0;
            id = strtol(pch,NULL,base);
        }
    }
    if( mg_http_get_var(querystr, "ledn", tmpstr, sizeof(tmpstr)) > 0 ) {
        ledn = clamp_num(strtod(tmpstr,NULL), UINT8_MAX);
        json_object_set_number(json_root_obj, "ledn", ledn);
    }
    if( mg_http_get_var(querystr, "bright", tmpstr, sizeof(tmpstr)) > 0 ) {
        bright = clamp_num(strtod(tmpstr,NULL), UINT8_MAX);
        json_object_set_number(json_root_obj, "bright", bright);
    }
    if( mg_http_get_var(querystr, "pattern", tmpstr, sizeof(tmpstr)) > 0 ) {
        strcpy(pattstr, tmpstr);
        json_object_set_string(json_root_obj, "pattern", pattstr);
    }
    if( mg_http_get_var(querystr, "pname", tmpstr, sizeof(tmpstr)) > 0 ||
        mg_http_get_var(querystr, "name", tmpstr, sizeof(tmpstr)) > 0 ) {
        strcpy(pnamestr, tmpstr);
        json_object_set_string(json_root_obj, "pname", pnamestr);
    }
    
    // handle URI endpoints
    if( mg_strcmp(uri, mg_str("/blink1")) == 0 ||
             mg_strcmp(uri, mg_str("/blink1/")) == 0 ||
             mg_strcmp(uri, mg_str("/blink1/id")) == 0 ||
             mg_strcmp(uri, mg_str("/blink1/id/")) == 0 ||
             mg_strcmp(uri, mg_str("/blink1/list")) == 0 ||
             mg_strcmp(uri, mg_str("/blink1/list/")) == 0 ||
             mg_strcmp(uri, mg_str("/blink1/enumerate")) == 0 ) {
        bool is_enumerate = (mg_strcmp(uri, mg_str("/blink1/enumerate")) == 0);
        sprintf(status, "blink1 %s", is_enumerate ? "enumerate":"id");
        cache_flush(0);
        blink1_enumerate();

        json_add_serialnums(json_root_obj);
        const char* blink1_serialnum = json_array_get_string(
            json_object_get_array(json_root_obj, "blink1_serialnums"), 0);
        if( blink1_serialnum ) {
            sprintf(tmpstr, "%s00000000", blink1_serialnum);
            json_object_set_string(json_root_obj, "blink1_id", tmpstr);
        }

        if( mg_strcmp(uri, mg_str("/blink1")) == 0 ||
            mg_strcmp(uri, mg_str("/blink1/")) == 0 ) {  // these also return current color
            uint16_t msecs = 0;
            blink1_device* dev = cache_getDeviceById(id);
            if( dev ) {
                int rc = blink1_readRGB(dev, &msecs, &rgb.r,&rgb.g,&rgb.b, 0);
                if( rc==-1 ) {
                    printf("error on readRGB\n");
                }
                cache_return(dev);
            }
        }
    }
    else if( mg_strcmp(uri, mg_str("/blink1/lastColor")) == 0 ||
             mg_strcmp(uri, mg_str("/blink1/lastcolor")) == 0 ) {
        sprintf(status, "success");
        
        uint16_t msecs = 0;
        blink1_device* dev = cache_getDeviceById(id);
        update_pattern_color(dev);
        rgb_t last_rgb = get_dev_state(dev)->rgb[ (ledn==2) ? 1 : 0 ];
        if( dev ) {
           int rc = blink1_readRGB(dev, &msecs, &rgb.r, &rgb.g, &rgb.b, 0);
           if( rc==-1 ) {
               printf("error on readRGB\n");
           }
           cache_return(dev);
        }
        
        json_add_serialnums(json_root_obj);
        sprintf(tmpstr, "#%02x%02x%02x", last_rgb.r, last_rgb.g, last_rgb.b);
        json_object_set_string(json_root_obj, "lastColor", tmpstr);
        json_object_set_number(json_root_obj, "lastLedn", ledn);
        json_object_set_string(json_root_obj, "cmd", "lastColor");
    }
    else if( mg_strcmp(uri, mg_str("/blink1/off")) == 0 ) {
        sprintf(status, "blink1 off");
        rgb.r = 0; rgb.g = 0; rgb.b = 0;
        stop_all_patterns();
        blink1_do_color(rgb, millis, id, ledn, bright, status);
    }
    else if( mg_strcmp(uri, mg_str("/blink1/on")) == 0 ) {
        sprintf(status, "blink1 on");
        rgb.r = 255; rgb.g = 255; rgb.b = 255;
        stop_all_patterns();
        blink1_do_color(rgb, millis, id, ledn, bright, status);
    }
    else if( mg_strcmp(uri, mg_str("/blink1/red")) == 0 ) {
        sprintf(status, "blink1 red");
        rgb.r = 255; rgb.g = 0; rgb.b = 0;
        stop_all_patterns();
        blink1_do_color(rgb, millis, id, ledn, bright, status);
    }
    else if( mg_strcmp(uri, mg_str("/blink1/green")) == 0 ) {
        sprintf(status, "blink1 green");
        rgb.r = 0; rgb.g = 255; rgb.b = 0;
        stop_all_patterns();
        blink1_do_color(rgb, millis, id, ledn, bright, status);
    }
    else if( mg_strcmp(uri, mg_str("/blink1/blue")) == 0 ) {
        sprintf(status, "blink1 blue");
        rgb.r = 0; rgb.g = 0; rgb.b = 255;
        stop_all_patterns();
        blink1_do_color(rgb, millis, id, ledn, bright, status);
    }
    else if( mg_strcmp(uri, mg_str("/blink1/cyan")) == 0 ) {
        sprintf(status, "blink1 cyan");
        rgb.r = 0; rgb.g = 255; rgb.b = 255;
        stop_all_patterns();
        blink1_do_color(rgb, millis, id, ledn, bright, status);
    }
    else if( mg_strcmp(uri, mg_str("/blink1/yellow")) == 0 ) {
        sprintf(status, "blink1 yellow");
        rgb.r = 255; rgb.g = 255; rgb.b = 0;
        stop_all_patterns();
        blink1_do_color(rgb, millis, id, ledn, bright, status);
    }
    else if( mg_strcmp(uri, mg_str("/blink1/magenta")) == 0 ) {
        sprintf(status, "blink1 magenta");
        rgb.r = 255; rgb.g = 0; rgb.b = 255;
        stop_all_patterns();
        blink1_do_color(rgb, millis, id, ledn, bright, status);
    }
    else if( mg_strcmp(uri, mg_str("/blink1/fadeToRGB")) == 0 ) {
        sprintf(status, "blink1 fadeToRGB");
        if( millis==0 ) { millis = default_fade_millis; }
        if( !rgb_ok ) {
            snprintf(status, sizeof(status), "bad hex color specified %s", rgbstr);
        }
        else if( blink1_do_color(rgb, millis, id, ledn, bright, status) == 0 ) {
            sprintf(status, "success");
        }
        json_add_serialnums(json_root_obj);
        sprintf(tmpstr, "#%02x%02x%02x", rgb.r, rgb.g, rgb.b);
        json_object_set_string(json_root_obj, "lastColor", tmpstr);
        json_object_set_number(json_root_obj, "lastTime", millis/1000.0);
        json_object_set_number(json_root_obj, "lastMillis", millis);
        json_object_set_number(json_root_obj, "lastLedn", ledn);
        json_object_set_string(json_root_obj, "cmd", "fadeToRGB");
    }
    else if( mg_strcmp(uri, mg_str("/blink1/blink")) == 0 ) {
        sprintf(status, "blink1 blink");
        if( rgb.r==0 && rgb.g==0 && rgb.b==0 ) { rgb.r=255; rgb.g=255; rgb.b=255; }
        if( count==0 ) { count = 3; }
        if( millis==0 ) { millis = 300; }
        int repeats = -1;
        patternline_t pattern[blink1_pattern_lines_max];
        blink1_adjustBrightness(bright, &rgb.r, &rgb.g, &rgb.b);
        sprintf(tmpstr, "%d,#%02x%02x%02x,%.3f,%d,#000000,%.3f,0",
                count, rgb.r,rgb.g,rgb.b, (float)millis/1000.0, ledn,
                (float)millis/1000.0);
        msg("blink pattstr:%s\n", tmpstr);
        int pattlen = parsePattern(tmpstr, &repeats, pattern);

        blink1_device* dev = cache_getDeviceById(id);
        if( dev ) {
            for( int i=0; i<pattlen; i++ ) {
                patternline_t pat = pattern[i];
                blink1_setLEDN(dev, pat.ledn);
                msg("  writing line %d: %02x,%02x,%02x : %d : %d\n",
                      i, pat.color.r,pat.color.g,pat.color.b, pat.millis, pat.ledn );
                blink1_writePatternLine(dev, pat.millis, pat.color.r, pat.color.g, pat.color.b, i);
            }
            blink1_playloop(dev, 1, 0/*startpos*/, pattlen-1/*endpos*/, count/*count*/);
            set_last_pattern(dev, "");
            cache_return(dev);
        }
        else { sprintf(status+strlen(status), ": no blink1 found"); }
    }

    else if( mg_strcmp(uri, mg_str("/blink1/pattern")) == 0 ||
             mg_strcmp(uri, mg_str("/blink1/patterns")) == 0 ||
             mg_strcmp(uri, mg_str("/blink1/pattern/")) == 0 ||
             mg_strcmp(uri, mg_str("/blink1/patterns/")) == 0 ) {       
        sprintf(status, "pattern results");

        // newest first, then built-in ones
        JSON_Value* array_val = json_value_init_array();
        JSON_Array * array = json_value_get_array(array_val);
        size_t n = json_object_get_count(json_patterns_obj);
        for( size_t i = n; i > 0; i-- ) {
            const char *name = json_object_get_name(json_patterns_obj, i-1);
            if( !is_pattern_builtin(name) ) {
                json_array_append_value(array, pattern_to_json(name));
            }
        }
        for( size_t i = 0; i < n; i++ ) {
            const char *name = json_object_get_name(json_patterns_obj, i);
            if( is_pattern_builtin(name) ) {
                json_array_append_value(array, pattern_to_json(name));
            }
        }

        json_object_set_value(json_root_obj, "patterns", array_val);
    }
    else if( mg_strcmp(uri, mg_str("/blink1/pattern/dump")) == 0 ) {
        sprintf(status, "blink1 patterns dump");
        json_object_set_value(json_root_obj, "pattern_dump", json_value_deep_copy(json_patterns_obj_val));
    }
    // add a pattern to the server's in-memory pattern list
    else if( mg_strcmp(uri, mg_str("/blink1/pattern/add")) == 0 ) {
        if( pnamestr[0] != 0 && pattstr[0] != 0 ) {
            // add entry to the global patterns list
            json_object_set_string(json_patterns_obj, pnamestr, pattstr);            
            // add the resulting pattern to the JSON response
            json_object_set_value(json_root_obj, "pattern", pattern_to_json(pnamestr));
            snprintf(status, sizeof(status), "pattern add: pattern '%s' added", pnamestr);
        }
        else {
            json_object_set_string(json_root_obj, "pattern", "");
            sprintf(status, (pnamestr[0] || pattstr[0]) ? "pattern add: no pattern added" :
                    "must specify 'name' and 'pattern' string");
        }        
    }
    else if( mg_strcmp(uri, mg_str("/blink1/pattern/del")) == 0 ) {
        const char* name = find_pattern(pnamestr);
        if( pnamestr[0] == 0 ) {
            sprintf(status, "must specify 'name' or 'id'");
        }
        else if( name ) {
            make_pattern_id(name, tmpstr, sizeof(tmpstr));
            snprintf(status, sizeof(status), "pattern '%s' deleted", tmpstr);
            delete_pattern(name);
        }
        else {
            sprintf(status, "pattern del: no pattern deleted");
        }
    }
        
    // play a pattern on the blink1, from blink(1)'s RAM buffer
    // note: this behavior is different than Blink1Control, where the
    // app is playing the pattern, leaving the blink(1)'s RAM pattern alone
    else if( mg_strcmp(uri, mg_str("/blink1/pattern/play")) == 0 ) {
        const char* name = NULL;
        // 'pname' specified, so use that instead of 'pattern'
        if( pnamestr[0] != 0 ) {
            name = find_pattern(pnamestr);
            const char* pstr = name ? json_object_get_string(json_patterns_obj, name) : NULL;
            snprintf(pattstr, sizeof(pattstr), "%s", pstr ? pstr : "");
        }
        if( pattstr[0] == 0 ) {
            sprintf(status, "pattern play: no pattern with that name");
        }
        else {
            snprintf(status, sizeof(status), "pattern play: playing %s", name ? pnamestr : pattstr);
        }
        
        if( pattstr[0] != 0 ) { 
            // lookup worked or using 'pattern' query arg, so parse the pattern str
            patternline_t pattern[blink1_pattern_lines_max];
            int repeats = -1;
            int pattlen = parsePattern(pattstr, &repeats, pattern);
            if( pattlen <= 0 ) {
                snprintf(status, sizeof(status), "pattern play: error: bad pattern");
                pattlen = 0;
            }
            char pattstr_verify[1000];   // hack
            // verify we get back the same pattern string we put in
            toPatternString(pattern, pattlen, repeats, pattstr_verify);
            if( count==0 ) { count = clamp_num(repeats, UINT8_MAX); }
        
            //msg("pname:%s pattstr:%s pattstr_verify:%s pattlen:%d, repeats:%d\n",
            //    pnamestr, pattstr, pattstr_verify, pattlen, repeats);
        
            json_object_set_string(json_root_obj, "pattern", pattstr_verify);
            blink1_device* dev = (pattlen > 0) ? cache_getDeviceById(id) : NULL;
            if( dev ) {
                for( int i=0; i<pattlen; i++ ) {
                    patternline_t pat = pattern[i];
                    rgb = pat.color;
                    blink1_adjustBrightness(bright, &rgb.r, &rgb.g, &rgb.b);
                    blink1_setLEDN(dev, pat.ledn);
                    //msg("    writing line %d: %02x,%02x,%02x : %d : %d\n",
                    //    i, pat.color.r,pat.color.g,pat.color.b, pat.millis, pat.ledn );
                    blink1_writePatternLine(dev, pat.millis, rgb.r, rgb.g, rgb.b, i);
                }
                msg("  playing pattern '%s' %d times on blink1\n",pattstr_verify,count);
                blink1_playloop(dev, 1 /*play/pause*/, 0 /*startpos*/, pattlen-1 /*endpos*/, count /*count*/);
                set_last_pattern(dev, name ? name : "");
                cache_return(dev);
            }
        }
    }
    // since patterns play on the blink1, just stop any pattern playing
    else if( mg_strcmp(uri, mg_str("/blink1/pattern/stop")) == 0 ) {
        snprintf(status, sizeof(status), "pattern stop: stopping %s",
                 pnamestr[0] ? pnamestr : "all patterns");
        bool found = id_given ? stop_pattern(id) : stop_all_patterns();
        if( !found ) { sprintf(status, "pattern stop: no blink1 found"); }
    }
    // like "/blink1/blink" but does it on the server
    else if( mg_strcmp(uri, mg_str("/blink1/blinkserver")) == 0 ) {
        sprintf(status, "blink1 blinkserver");
        //if( r==0 && g==0 && b==0 ) { r = 255; g = 255; b = 255; }
        if( millis==0 ) { millis = 200; }
        clamp_blocking(&millis, &count);

        blink1_device* dev = cache_getDeviceById(id);
        if( dev ) {
            blink1_adjustBrightness( bright, &rgb.r, &rgb.g, &rgb.b);
            //msg("rgb:%d,%d,%d\n",r,g,b);
            for( int i=0; i<count; i++ ) {
                blink1_fadeToRGBN( dev, millis/2, rgb.r,rgb.g,rgb.b, ledn );
                blink1_sleep( millis/2 ); // fixme
                blink1_fadeToRGBN( dev, millis/2, 0,0,0, ledn );
                blink1_sleep( millis/2 ); // fixme
                set_last_color(dev, (rgb_t){0,0,0}, ledn);
            }
            cache_return(dev);
        }
        else { sprintf(status+strlen(status), ": no blink1 found"); }
    }
    //else if( mg_http_match_uri(hm, "/blink1/servertickle/*")) { 
    else if( mg_strcmp(uri, mg_str("/blink1/servertickle/on")) == 0 ||
             mg_strcmp(uri, mg_str("/blink1/servertickle/off")) == 0 ) {
        bool st_on = (mg_strcmp(uri, mg_str("/blink1/servertickle/on")) == 0);
        if( millis==0 ) { millis = 2000; }
        sprintf(status, "blink1 servertickle %s", st_on? "on":"off");
        uint8_t start_pos = 0;
        uint8_t end_pos = 0;
        uint8_t st_off_state = 0;
        blink1_device* dev = cache_getDeviceById(id);
        if( dev ) {
            blink1_serverdown( dev, st_on, millis, st_off_state, start_pos, end_pos );
            cache_return(dev);
        }
        else { sprintf(status+strlen(status), ": no blink1 found"); }
        json_object_set_string(json_root_obj, "on", st_on? "1":"0");
    }
    else if( mg_strcmp(uri, mg_str("/blink1/random")) == 0 ) {
        sprintf(status, "blink1 random");
        if( count==0 ) { count = 1; }
        if( millis==0 ) { millis = 200; }
        clamp_blocking(&millis, &count);
        blink1_device* dev = cache_getDeviceById(id);
        for( int i=0; i<count; i++ ) {
            rgb.r = rand() % 256;
            rgb.g = rand() % 256;
            rgb.b = rand() % 256;
            set_last_color(dev, rgb, ledn);
            if( dev ) {
                rgb_t c = rgb;
                blink1_adjustBrightness( bright, &c.r, &c.g, &c.b);
                blink1_fadeToRGBN( dev, millis/2, c.r,c.g,c.b, ledn );
                blink1_sleep( millis/2 ); // fixme
            }
        }
        if( dev ) { cache_return(dev); }
        else { sprintf(status+strlen(status), ": no blink1 found"); }
    }

    // set JSON values that exist for all requests
    json_object_set_string(json_root_obj, "status", status);
    json_object_set_string(json_root_obj, "version", blink1_server_version);
    sprintf(tmpstr, "#%02x%02x%02x", rgb.r, rgb.g, rgb.b);
    json_object_set_string(json_root_obj, "rgb", tmpstr);
    json_object_set_number(json_root_obj, "millis", millis);

    
    // check if we've handled json        
    if( status[0] != '\0' ) {  // status set, json was handled
        resp_code = 200;
        sprintf(tmpstr, "#%02x%02x%02x", rgb.r,rgb.g,rgb.b );
        mg_printf(c, "HTTP/1.1 %d OK\r\n", resp_code);
        mg_printf(c, "Content-type: application/json\r\n");
        mg_printf(c, "X-Content-Type-Options: nosniff\r\n");
        mg_printf(c, "%s", cors_headers);
        mg_printf(c, "Transfer-Encoding: chunked\r\n\r\n");
        
        char* json_string = json_serialize_to_string_pretty(json_root_val);
        mg_http_printf_chunk(c, "%s", json_string);

        json_free_serialized_string(json_string);
        json_value_free(json_root_val);
    
        mg_http_write_chunk(c, "", 0); /* Send empty chunk, the end of response */
    }
    else {
        json_value_free(json_root_val);
        if( show_html ) {
            if( mg_strcmp(uri, mg_str("/")) == 0 ) {
                resp_code = 302;
                mg_http_reply(c, resp_code, "Location: /index.html\r\n", "");
            }
            else {
                struct mg_http_serve_opts opts = {
                    .root_dir = "/",
                    .fs = &mg_fs_packed
                };
                mg_http_serve_dir(c, ev_data, &opts);
            }
        }
        else if ( mg_strcmp(uri, mg_str("/")) == 0 ) { // non-html request for homepage
            resp_code = 200;
            mg_http_reply(c, resp_code, "",
                          "Welcome to %s api server. All endpoints start with '/blink1'.\r\n",
                          blink1_server_name);
        }
        else {
            mg_http_reply(c, 404, NULL, "Not found\n");        
        }
    }

    // access logging
    if( enable_logging ) { 
        log_access(c, uri_str, resp_code);
    }
}

// ----------------------------------------------------------------------

// Handle interrupts, like Ctrl-C
static int s_signo;
static void signal_handler(int signo) {
  s_signo = signo;
}

int main(int argc, char *argv[]) {
    struct mg_mgr mgr;
    struct mg_connection *c;
    int port;
    
    setbuf(stdout,NULL);  // turn off stdout buffering for Windows
    srand(time(NULL) * getpid());

    // parse options
    int option_index = 0, opt;
    char* opt_str = "qvhp:H:U:A:Nlj:";
    static struct option loptions[] = {
      //{"verbose",      optional_argument, 0,      'v'},
      //{"baseurl",      required_argument, 0,      'U'},
        {"quiet",        optional_argument, 0,      'q'},
        {"host",         required_argument, 0,      'H'},
        {"port",         required_argument, 0,      'p'},
        {"patternsjson", required_argument, 0,      'j'},
        {"no-html",      no_argument,       0,      'N'},
        {"logging",      no_argument,       0,      'l'},
        {"help",         no_argument, 0,            'h'},
        {"version",      no_argument, 0,            'V'},
        {NULL,           0,           0,             0 },
    };

    while(1) {
        opt = getopt_long_only(argc, argv, opt_str, loptions, &option_index);
        if (opt==-1) break; // parsed all the args
        switch (opt) {
        case 'h':
            usage();
            exit(1);
            break;
        case 'V':
            printf("%s version %s\n", blink1_server_name,blink1_server_version);
            exit(1);
            break;
        case 'v':
            break;
        case 'N':
            show_html = false;
            break;
        case 'l':
            enable_logging = true;
            break;
        case 'q':
            msg_setquiet(1);
            break;
        case 'H':
            snprintf(http_listen_host, sizeof(http_listen_host), "%s", optarg);
            break;
        case 'p':
            port = strtod(optarg,NULL);
            if( port > 0 && port < 65535 ) {
                http_listen_port = port;
            }
            else {
                printf("bad port specified: %s\n", optarg);
            }
            break;
        case 'j':
            snprintf(patterns_json_fname, sizeof(patterns_json_fname), "%s", optarg);
            break;
        case 'd':
            // s_http_server_opts.document_root = optarg;
            // char path[MAX_PATH_SIZE];
            // cs_stat_t st;
            // for( int i=0; i< sizeof(index_files)/sizeof(char* const); i++ ) {
            //     snprintf(path, sizeof(path), "%s/%s", s_http_server_opts.document_root, index_files[i]);
            //     if( mg_stat(path, &st) == 0 ) {
            //         serve_index = true;
            //         break;
            //     }
            // }
            break;
        }
    } //while(1) arg parsing

    // JSON pattern loading or built-in
    char pattern_status[128] = {0};
    if( patterns_json_fname[0] != 0 && access(patterns_json_fname, R_OK|W_OK) != 0) {
        fprintf(stderr, "cannot access patterns file %s\n", patterns_json_fname);
        snprintf(pattern_status, sizeof(pattern_status), "bad patterns file");
        patterns_json_fname[0] = 0;  // fall through to built-in patterns
    }
    json_patterns_obj_val = json_parse_file(patterns_json_fname);
    json_patterns_obj     = json_value_get_object(json_patterns_obj_val);
           
    if( json_patterns_obj_val == NULL ) {  // error or no file
        // populate the system patterns array into a JSON dict object
        int cnt = sizeof(blink1_patterns)/sizeof(blink1_pattern_info);
        json_patterns_obj_val = json_value_init_object();
        json_patterns_obj = json_object(json_patterns_obj_val);
        for(int i=0; i<cnt; i++) { 
            json_object_set_string(json_patterns_obj,
                                   blink1_patterns[i].name,
                                   blink1_patterns[i].str);
        }
        snprintf(pattern_status, sizeof(pattern_status), "built-in-patterns");
    }
    else {
        snprintf(pattern_status, sizeof(pattern_status), "patterns:%s", patterns_json_fname);
    }

    
    printf("%s version %s: running on http://%s:%d/ (%s, %s)\n",
           blink1_server_name, blink1_server_version,
           http_listen_host,  http_listen_port,
           (show_html) ? "html help enabled": "no html help",
           pattern_status);

    snprintf(http_listen_url, sizeof(http_listen_url), "http://%s:%d/",
           http_listen_host, http_listen_port);

    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);

    json_set_float_serialization_format("%.10g");  // so 2.7 isn't 2.7000000000000002

    mg_log_set(MG_LL_INFO);  // default logs every request
    mg_mem_files = mg_packed_files;  // html help
    mg_mgr_init(&mgr);

    if ((c = mg_http_listen(&mgr, http_listen_url, ev_handler, &mgr)) == NULL) {
        MG_LOG(MG_LL_ERROR, ("Cannot listen on %s.", http_listen_url));
        exit(EXIT_FAILURE);
    }

    while (s_signo == 0) {
        mg_mgr_poll(&mgr, 1000);
        cache_flush(idle_atime);
    }
    mg_mgr_free(&mgr);

    if(patterns_json_fname[0] !=0 ) {
        printf("Saving patterns to %s\n", patterns_json_fname);
        json_serialize_to_file_pretty(json_patterns_obj_val, patterns_json_fname);
    }
    json_value_free(json_patterns_obj_val);

    return 0;
}
