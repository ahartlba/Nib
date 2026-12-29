// The interface between Nib and its plugins. See docs/plugins.md.
//
// The same source builds in two ways: into Nib itself, for the plugins that come with it, and into a WebAssembly file
// that runs confined, for all others. So this is plain C, and no struct holds a pointer: text inside of
// an array is an offset into one block of UTF-8 that goes with it. A whole array crosses the border in one call.
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define NIB_API 1  // functions, events and kinds are only ever added; plugin.json names the number a plugin was written for

#ifdef __wasm__
#define NIB_IMPORT(name) __attribute__((import_module("nib"), import_name(#name)))
#else
#define NIB_IMPORT(name)
#endif

typedef int32_t NibDoc;                         // an open file; 0 means none
typedef struct { int32_t line, byte; } NibPos;  // both from 0, bytes of UTF-8
typedef struct { NibPos start, end; } NibRange;
typedef struct { uint32_t at, size; } NibText;  // a part of the text block

// ---------------------------------------------------------------- what Nib tells a plugin

// Events arrive one after the other, on a thread that is not the window's. What a function says about a file fits the
// event being handled, even if the person typed on since then.
enum {
    NIB_START = 1,   // before anything else; forget what an earlier run left in static variables
    NIB_STOP,        // the plugin is turned off or Nib quits
    NIB_COMMAND,     // id: index in "commands" of plugin.json, doc and range: the file in front and its selection
    NIB_SETTINGS,    // settings changed
    NIB_DOC_OPEN,    // doc. Also after it got another name or language
    NIB_DOC_CLOSE,
    NIB_DOC_CHANGE,  // range: the lines that are new, end not included; a: how many lines were there. Quick changes arrive as one
    NIB_DOC_SAVED,
    NIB_SELECTION,   // doc, range: the main selection
    NIB_VIEW,        // range: the visible lines, end not included
    NIB_FOLDER,      // another folder was opened
    NIB_TIMER,       // id: from nib_timer
    NIB_PICK,        // id: as given to nib_pick, nib_menu, nib_ask or nib_prompt, a: which item. nib_said: what was typed
    NIB_RAN,         // id: from nib_run, a: how the program ended, 0 is well, -1: it did not start, -2: it took too long. nib_said: its output
    NIB_HOVER,       // id: for nib_card, doc, range: the place, a: 1 if a bar was clicked
    NIB_CARD,        // id: the button that was pressed, doc, range: the place the card is about
    NIB_PANEL,       // id: a part of the panel, a: what to do with it, see NIB_DO_. nib_said: the text in the field
    NIB_PAGE,        // a: the row somebody opened, or -1: the page is closed. nib_said: its key
    NIB_TOUCH,       // doc, range: the line, id: the kind of mark that was clicked, a: which button
    NIB_ACTIVE,      // a: 1 if Nib is in front, and 2 if the sidebar shows
    NIB_KEY,         // for nib_keys. nib_said: the name of a key, or the text that was typed if a is 1. range: where the selection began and, as its end, the caret
    NIB_OUTPUT,      // id: from nib_start. nib_said: what the program wrote since then. NIB_RAN tells its end
    NIB_GRAPH,       // id: what was done, see NIB_GRAPH_, a: the part. nib_said: the id of the point or name
    NIB_SIDES        // doc, id: what was done, see NIB_SIDES_, a: the block
};
typedef struct {
    int32_t kind, id, a, revision;
    NibDoc doc;
    NibRange range;
    NibText text;    // not used, see nib_said
} NibEvent;

// What a plugin consists of. Returns 0. In WebAssembly these are two functions: nib_place says where Nib shall write the
// event, nib_event handles it. Every parameter is an i32 there, and a struct is passed as its address.
#ifdef __wasm__
#define NIB_PLUGIN(name) \
    __attribute__((export_name("nib_place"))) NibEvent* nib_place(void) { static NibEvent e; return &e; } \
    __attribute__((export_name("nib_event"))) int32_t nib_event(const NibEvent* e, const char* text)
#else
#define NIB_PLUGIN(name) int32_t nib_plugin_##name(const NibEvent* e, const char* text)
#endif
typedef int32_t (*NibPluginFn)(const NibEvent* e, const char* text);

// Functions that fill "out" return the size they need, and write nothing if that is more than room. There is no 0 at the end.

// The text that belongs to the event being handled. With NIB_COMMAND: the path the command is about, such as one chosen in the tree
NIB_IMPORT(said) uint32_t nib_said(char* out, uint32_t room);

// ---------------------------------------------------------------- reading a file

NIB_IMPORT(text) uint32_t nib_text(NibDoc doc, int32_t line, int32_t count, char* out, uint32_t room);  // whole lines, joined with "\n"
NIB_IMPORT(lines) int32_t nib_lines(NibDoc doc);
NIB_IMPORT(revision) int32_t nib_revision(NibDoc doc);
NIB_IMPORT(front) NibDoc nib_front(void);
enum {
    NIB_INFO_PATH,
    NIB_INFO_LANGUAGE,
    NIB_INFO_FOLDER,   // from here on without a file, except for the last one
    NIB_INFO_SYSTEM,   // macos, windows or linux
    NIB_INFO_PAGE,     // the key of the page in front, see nib_page. A command then has doc 0 and the caret's row
    NIB_INFO_UNSAVED,  // "1" if the file has changes that are not saved
    NIB_INFO_OWN       // a folder for files of its own. Only for plugins that come with Nib
};
NIB_IMPORT(info) uint32_t nib_info(NibDoc doc, int32_t what, char* out, uint32_t room);

// The parts the text is coloured by. Plain text between them is left out. Notebooks have none.
enum { NIB_TOK_TEXT, NIB_TOK_KEYWORD, NIB_TOK_TYPE, NIB_TOK_FUNCTION, NIB_TOK_STRING, NIB_TOK_NUMBER, NIB_TOK_COMMENT, NIB_TOK_CONSTANT, NIB_TOK_PREPROC, NIB_TOK_OPERATOR, NIB_TOK_BRACKET, NIB_TOK_KEY, NIB_TOK_BUILTIN };
typedef struct { int32_t line, byte, size, kind; } NibToken;
NIB_IMPORT(tokens) uint32_t nib_tokens(NibDoc doc, int32_t line, int32_t count, NibToken* out, uint32_t room);  // both in tokens

// ---------------------------------------------------------------- changing it
// Plugins from others need "edit" in their permissions for nib_edit and nib_option.

typedef struct { NibRange range; NibText text; } NibEdit;
// Sorted, and not overlapping. One step for undo. Nothing happens if the file is no longer at this revision; the plugin
// then hears of the change and can try again.
NIB_IMPORT(edit) void nib_edit(NibDoc doc, int32_t revision, const NibEdit* edits, uint32_t count, const char* text, uint32_t size);
NIB_IMPORT(select) void nib_select(NibDoc doc, NibRange selection);  // the caret goes to its end, which may come before its start
NIB_IMPORT(join) void nib_join(NibDoc doc, int32_t on);  // everything between 1 and 0 becomes one step for undo, typing included. Needs "edit"
NIB_IMPORT(open) void nib_open(const char* place, uint32_t size);  // file[:line[:column]], from 1. For plugins from others: in the open folder, or open already
// How this file is edited and saved, stronger than the settings. -1: as in the settings
enum { NIB_OPT_TAB_SIZE, NIB_OPT_INSERT_SPACES, NIB_OPT_TRIM_TRAILING, NIB_OPT_FINAL_NEWLINE, NIB_OPT_CRLF, NIB_OPT_COUNT };
NIB_IMPORT(option) void nib_option(NibDoc doc, int32_t option, int32_t value);

// ---------------------------------------------------------------- marks in the text

enum {
    NIB_MARK_COLOUR,     // the letters
    NIB_MARK_BACK,       // behind them
    NIB_MARK_UNDERLINE,
    NIB_MARK_SQUIGGLE,
    NIB_MARK_GUTTER,     // a sign beside the line. From here on, marks belong to a whole line
    NIB_MARK_LINE,       // behind the whole line
    NIB_MARK_BAR,        // a bar beside the line, also shown on the scroll bar. A click asks for a card with NIB_HOVER
    NIB_MARK_GONE,       // the same for lines that are missing above this one
    NIB_MARK_NOTE,       // text after the line, shown where the caret or the pointer is
    NIB_MARK_END,        // text after the line, always shown
    NIB_MARK_BUTTONS,    // buttons after the line, their names divided by \t. NIB_TOUCH
    NIB_MARK_BESIDE,     // a column before the line numbers: left \t right \t what tells it from the line above. Not repeated if equal. NIB_TOUCH
    NIB_MARK_DOT         // a dot beside the line, such as a breakpoint
};
// Colours by their part in the theme, so that they fit every theme
enum { NIB_TEXT, NIB_MUTED, NIB_FAINT, NIB_ACCENT, NIB_ERROR, NIB_WARNING, NIB_NOTE, NIB_ADDED, NIB_CHANGED, NIB_REMOVED, NIB_COLOURS };
typedef struct { NibRange range; uint16_t kind, colour; NibText text; } NibMark;
// Replaces what this plugin has marked in this layer, 0 to 7, on lines first to last, last not included. Nib moves marks
// along with edits, and marks for an older revision as well, so a plugin never has to hurry and nothing flickers.
NIB_IMPORT(marks) void nib_marks(NibDoc doc, int32_t revision, int32_t layer, int32_t first, int32_t last, const NibMark* marks, uint32_t count, const char* text, uint32_t size);

// ---------------------------------------------------------------- the person

typedef struct { NibText label, detail, tag; } NibItem;
NIB_IMPORT(pick) void nib_pick(int32_t id, const char* title, uint32_t title_size, const NibItem* items, uint32_t count, const char* text, uint32_t size);
NIB_IMPORT(toast) void nib_toast(const char* text, uint32_t size, int32_t error);
NIB_IMPORT(menu) void nib_menu(int32_t id, const NibItem* items, uint32_t count, const char* text, uint32_t size);  // at the pointer; no label: a line. NIB_PICK
NIB_IMPORT(ask) void nib_ask(int32_t id, const char* question, uint32_t question_size, const char* detail, uint32_t detail_size, const char* buttons, uint32_t buttons_size);  // divided by \n. NIB_PICK with the button; the last one also stands for Escape
NIB_IMPORT(prompt) void nib_prompt(int32_t id, const char* title, uint32_t title_size, const char* text, uint32_t size);  // for a line of text. NIB_PICK once Enter is pressed
NIB_IMPORT(copy) void nib_copy(const char* text, uint32_t size);  // to the clipboard
NIB_IMPORT(command) void nib_command(const char* id, uint32_t size);  // any command of Nib. For plugins from others: their own, and those in their permissions

// ---------------------------------------------------------------- what a plugin shows
// Always data. Nib draws it, so it fits every theme.

// The parts a panel or a card consists of
enum {
    NIB_PART_NOTE,     // a line of text
    NIB_PART_BUTTON,
    NIB_PART_FIELD,    // for a line of text, one in a panel. detail: what it is for, as long as it is empty
    NIB_PART_HEADING,  // above items
    NIB_PART_ITEM,     // of a list. detail: smaller, after the text. tag: at the right
    NIB_PART_SIGN      // a sign beside the title of a panel. text: which one, "graph" or "branch"
};
enum {
    NIB_PART_STRONG = 1,      // the button to press
    NIB_PART_WANTS_TEXT = 2,  // strong only once there is something in the field
    NIB_PART_OFF = 4,         // a button that cannot be pressed now
    NIB_PART_JOINED = 8,      // a button that shares its row with the next one
    NIB_PART_STRUCK = 16,
    NIB_PART_ENTER = 64,      // of a field: Enter is enough for NIB_DO_SUBMIT
    NIB_PART_CODE = 32,       // in the font for code, never broken into lines
    NIB_PART_ADD = 1 << 8,    // the signs an item has, and so what can be done with it
    NIB_PART_REMOVE = 1 << 9,
    NIB_PART_UNDO = 1 << 10,
    NIB_PART_RUN = 1 << 11,
    NIB_PART_MENU = 1 << 12,  // a right click asks for NIB_DO_MENU
    NIB_PART_INDENT = 1 << 16 // times how deep it is, up to 15
};
typedef struct { int32_t id; uint16_t kind, colour; uint32_t flags; NibText text, detail, tag, file; } NibPart;  // file: an item can be dragged into the editor
enum { NIB_DO_OPEN, NIB_DO_ADD, NIB_DO_REMOVE, NIB_DO_UNDO, NIB_DO_RUN, NIB_DO_MENU, NIB_DO_SUBMIT, NIB_DO_SHOWN, NIB_DO_TYPED };  // SUBMIT: Command or Ctrl and Enter. OPEN with id 0: the title of the panel
// The panel in the sidebar, for plugins that have "panel" in plugin.json. What comes before the first heading or item stays at
// the top. An item keeps being chosen as long as its id is there. title: "" for the one in plugin.json
NIB_IMPORT(panel) void nib_panel(const char* title, uint32_t title_size, const NibPart* parts, uint32_t count, const char* text, uint32_t size);
NIB_IMPORT(field) void nib_field(const char* text, uint32_t size);  // puts this into the panel's field
// Answers NIB_HOVER, any time later, and as often as there is more to say. Notes and buttons
NIB_IMPORT(card) void nib_card(int32_t id, const NibPart* parts, uint32_t count, const char* text, uint32_t size);

// A read-only page, such as a comparison
enum {
    NIB_ROW_TEXT,
    NIB_ROW_TITLE,
    NIB_ROW_NOTE,
    NIB_ROW_FILE,     // what follows is from this file, and coloured in its language
    NIB_ROW_GAP,
    NIB_ROW_ADDED,
    NIB_ROW_REMOVED,
    NIB_ROW_KINDS
};
typedef struct { int32_t kind, before, after; NibText text, language; } NibRow;  // before, after: line numbers from 1, 0: none. language: with NIB_ROW_FILE, such as python
// Opens the page with this key, or brings it up to date. at: the row to start at, or -1 to only do something if it is open.
// Without rows it only goes there.
NIB_IMPORT(page) void nib_page(const char* key, uint32_t key_size, const char* title, uint32_t title_size, const NibRow* rows, uint32_t count, const char* text, uint32_t size, int32_t at);

// A page of formatted Markdown. key as with nib_page: a double click tells NIB_PAGE the line, from 0. Pictures and links are found from
// the folder. Without NIB_SHOW_OPEN only a page that is there is brought up to date.
enum {
    NIB_SHOW_OPEN = 1,
    NIB_SHOW_BESIDE = 2,  // in a pane of its own, and the text stays in front
    NIB_SHOW_GO = 4,      // scrolls to the line "at"
    NIB_SHOW_KEEP = 8     // the text is still the same, and not given
};
NIB_IMPORT(markdown) void nib_markdown(const char* key, uint32_t key_size, const char* title, uint32_t title_size, const char* folder, uint32_t folder_size, const char* text, uint32_t size, int32_t at, int32_t flags);

// A page with points on lanes, such as the commits of a repository. A plugin has one. Each point is a row, and lines lead
// from the middle of a row to the middle of the next one. Names are labels in front of the text, and can be dragged
// onto each other. What was chosen stays chosen as long as its id is there.
enum { NIB_POINT_HOLLOW = 1, NIB_POINT_SMALL = 2, NIB_POINT_HERE = 4, NIB_POINT_GO = 8 };  // HERE: where the person is. GO: choose this one
typedef struct { NibText id, text, detail, tag, find; int32_t lane; uint16_t colour, flags; } NibPoint;  // colour: any number, there are eight. find: more to look for than what is shown
typedef struct { int32_t row, from, to, colour; } NibLine;  // sorted by row
enum { NIB_NAME_BRANCH, NIB_NAME_REMOTE, NIB_NAME_TAG, NIB_NAME_STASH, NIB_NAME_KINDS };
typedef struct { int32_t row; uint16_t kind, here; NibText id, text; } NibName;  // sorted by row
enum { NIB_GRAPH_OPEN = 1, NIB_GRAPH_MORE = 2 };  // OPEN: opens the page or goes there. MORE: there are more points than these
NIB_IMPORT(graph) void nib_graph(const char* title, uint32_t title_size, const NibPoint* points, uint32_t count, const NibLine* lines, uint32_t line_count, const NibName* names, uint32_t name_count, const char* text, uint32_t size, int32_t flags);
// The buttons and notes above the points (0), or what is said about the chosen one beside them (1): notes, buttons, headings and items
NIB_IMPORT(about) void nib_about(int32_t where, const NibPart* parts, uint32_t count, const char* text, uint32_t size);
enum {
    NIB_GRAPH_CHOSEN,     // a point
    NIB_GRAPH_DO,         // a double click or Enter on it
    NIB_GRAPH_MENU,       // a right click
    NIB_GRAPH_NAME_DO,    // the same for a name
    NIB_GRAPH_NAME_MENU,
    NIB_GRAPH_DROP,       // nib_said: the id of the name that was dragged, \n, and that of the one it was dropped on
    NIB_GRAPH_LOAD,       // the end is near, or something is looked for
    NIB_GRAPH_PART,       // a: a button or item of nib_about
    NIB_GRAPH_PART_MENU,
    NIB_GRAPH_CLOSED
};

// Shows two texts side by side above a file, such as the two sides of a merge, with the file as the result below. In a block
// either side can be switched on and off. Nib tells the plugin with NIB_SIDES, and the plugin changes the file and sends
// the blocks again. Without rows: only the blocks are new. Without rows and blocks: the file is alone again. Needs "edit".
typedef struct { int32_t left, right, block; uint32_t fresh; NibText left_text, right_text; } NibSide;  // left, right: line numbers from 1, 0: none. block: or -1. fresh: 1 left, 2 right
enum { NIB_BLOCK_LEFT = 1, NIB_BLOCK_RIGHT = 2, NIB_BLOCK_SWAPPED = 4, NIB_BLOCK_OPEN = 8, NIB_BLOCK_EDITED = 16, NIB_BLOCK_GO = 32 };  // GO: scroll there
typedef struct { int32_t line; uint32_t flags; } NibBlock;  // line: in the file
NIB_IMPORT(sides) void nib_sides(NibDoc doc, const char* titles, uint32_t titles_size, const NibSide* rows, uint32_t count, const NibBlock* blocks, uint32_t block_count, const char* text, uint32_t size);  // titles: divided by \n
enum { NIB_SIDES_LEFT, NIB_SIDES_RIGHT, NIB_SIDES_ALL_LEFT, NIB_SIDES_ALL_RIGHT, NIB_SIDES_NEXT, NIB_SIDES_PREVIOUS, NIB_SIDES_DONE, NIB_SIDES_CLOSED };

typedef struct { NibText path; uint16_t colour, reserved; char tag[4]; } NibFile;
NIB_IMPORT(files) void nib_files(const NibFile* files, uint32_t count, const char* text, uint32_t size);  // colours them in the tree, and the folders they are in
NIB_IMPORT(status) void nib_status(const char* text, uint32_t size);  // a word in the corner of the window. A click opens the panel
// Names something that is the case, for "when" of keys and "fileMenu" in plugin.json. Has to begin with the name of the plugin
NIB_IMPORT(context) void nib_context(const char* name, uint32_t size, int32_t on);

// Sends the keys pressed in a file to this plugin instead: those named, such as "escape ctrl+d", and with text 1 whatever is
// typed. One after the other: the next key waits until all that the last one led to is done. No names and 0: gives them back.
// Plugins from others need "keys" in their permissions
NIB_IMPORT(keys) void nib_keys(int32_t text, const char* names, uint32_t size);
NIB_IMPORT(again) void nib_again(void);  // NIB_KEY once more, with nothing said, when all that was asked for up to here is done. Before the next key
enum { NIB_CARET_SETTING, NIB_CARET_LINE, NIB_CARET_BLOCK, NIB_CARET_UNDERLINE };
NIB_IMPORT(caret) void nib_caret(int32_t style);

// ---------------------------------------------------------------- programs and files

// Starts a program and answers with NIB_RAN. args: each ends with a 0. Those that look like NAME=value and come first are for
// its environment. ms: how long it may take. Plugins from others need its name in "run" of their permissions
enum { NIB_RUN_ERRORS = 1 };  // what it says about errors is part of the output
NIB_IMPORT(run) int32_t nib_run(const char* folder, uint32_t folder_size, const char* args, uint32_t size, const char* input, uint32_t input_size, int32_t ms, int32_t flags);
// For a program that keeps running and is talked to. NIB_OUTPUT, and NIB_RAN once it ends. Allowed like nib_run
NIB_IMPORT(start) int32_t nib_start(const char* folder, uint32_t folder_size, const char* args, uint32_t size, int32_t flags);
NIB_IMPORT(send) void nib_send(int32_t id, const char* text, uint32_t size);
NIB_IMPORT(end) void nib_end(int32_t id);
NIB_IMPORT(stamp) int32_t nib_stamp(const char* path, uint32_t size);  // another number once the file has changed, 0 if there is none. Allowed like nib_read
NIB_IMPORT(trash) void nib_trash(const char* path, uint32_t size);     // needs "trash" in the permissions
// Reads a file again and drops what was not saved, which needs "edit". 0: looks at once which files changed on the disk
NIB_IMPORT(reload) void nib_reload(NibDoc doc);

// ---------------------------------------------------------------- the rest

NIB_IMPORT(setting) uint32_t nib_setting(const char* key, uint32_t key_size, char* out, uint32_t room);  // as JSON; only those in plugin.json
NIB_IMPORT(set) void nib_set(const char* key, uint32_t key_size, const char* json, uint32_t size);  // writes one of its own settings
NIB_IMPORT(store) void nib_store(const char* key, uint32_t key_size, const char* value, uint32_t size);   // kept for the open folder
NIB_IMPORT(stored) uint32_t nib_stored(const char* key, uint32_t key_size, char* out, uint32_t room);
NIB_IMPORT(timer) int32_t nib_timer(int32_t ms);  // once
// With "files": "read" what is inside of the open folder, and with "names" files of that name beside or above an open file.
// -1 if there is none or it is not allowed.
// A plugin from others that breaks a rule is stopped: 5 seconds for an event, 256 MB of memory, and only its own memory.
NIB_IMPORT(read) int32_t nib_read(const char* path, uint32_t path_size, char* out, uint32_t room);
#ifdef __cplusplus
}
#endif
