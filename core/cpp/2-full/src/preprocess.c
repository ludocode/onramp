/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2024-2026 Fraser Heavy Software
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#include "preprocess.h"

#include <stdlib.h>
#include <assert.h>

#include "directive.h"
#include "emit.h"
#include "file.h"
#include "lexer.h"
#include "libo-otable.h"
#include "libo-vector.h"
#include "macro.h"
#include "options.h"
#include "stream.h"
#include "strings.h"
#include "token.h"

/**
 * Maximum number of input files to keep open at a time.
 *
 * The preprocessor will close least-recently-used files and re-open them as
 * needed in order to limit the total number of open files.
 *
 * This can't be less than 2 because we never close the original input file
 * (since in a hosted environment it may be a stream.)
 */
#define MAX_OPEN_INPUT_FILES 5
// TODO make sure we never unload the input file in case it's a stream.

/**
 * Stack of files currently waiting on `#include` directives. Each time we
 * reach an `#include`, the current file is pushed onto this stack and a new
 * file is created. Whenever we reach the end of the current file, we pop the
 * top file off the stack and continue parsing.
 */
static vector_t files;

/**
 * A file that was matched to an include guard, as an entry in the guards table.
 */
typedef struct guard_t {
    string_t* filename;
    string_t* macro;
} guard_t;

/**
 * The table of seen include guards keyed by filename.
 */
static otable_t* guards;

void preprocess_setup(void) {
    vector_init(&files);
    guards = otable_new();
}

void preprocess_teardown(void) {
    for (void** entry = otable_begin(guards); entry;
            entry = otable_next(guards, entry))
    {
        guard_t* guard = *entry;
        string_deref(guard->filename);
        string_deref(guard->macro);
        free(guard);
    }
    otable_delete(guards);

    assert(vector_is_empty(&files));
    vector_destroy(&files);
}

/**
 * Prepare to include a new file.
 *
 * This may unload an open file to make room.
 */
static void preprocess_prepare_include(void) {
    // TODO if this is > MAX_OPEN_INPUT_FILES, unload n - max + 1 (the +1 keeps the initial file)
    // TODO actually need to do the unload before including the file
}

/**
 * Performs an include of the given file.
 *
 * Note that includes are not recursive. This points the stream to the
 * new file and then returns.
 */
static void preprocess_include_file(string_t* filename, FILE* file, struct token_t* source) {

    // check if we've seen an include guard for this file
    bool guard_exists = false;
    uint32_t hash = string_hash(filename);
    for (void** entry = otable_find(guards, hash); entry;
            entry = otable_collision(guards, entry, hash))
    {
        guard_t* guard = *entry;
        if (string_equal(guard->filename, filename)) {
            if (macro_find(guard->macro)) {
                // Found an include guard! Skip processing.
                //trace("Skipping include of: %s due to guard on: %s\n", filename->bytes, guard->macro->bytes);
                emit_newline_if_needed();
                fclose(file);
                return;
            }
            // The file has an include guard but it has been #undef'd (or it
            // was never defined in the first place.)
            //trace("Found include guard for: %s but macro: %s is not defined.\n", filename->bytes, guard->macro->bytes);
            guard_exists = true;
            break;
        }
    }

    if (file_current != NULL) {
        emit_pragma_file_push();
        vector_append(&files, file_current);
    }
    file_current = file_new(filename, file, source);
    lexer_current = file_current->lexer;
    emit_location_start(filename);
    //trace("pushed file %s %p\n", filename->bytes, (void*)file_current);

    if (guard_exists) {
        // This file is already in the guards table. In order to prevent a
        // duplicate entry we cancel the include guard detection.
        //trace("Disabling redundant guard detection of: %s\n", filename->bytes);
        file_current->guard_state = guard_state_fail;
    }
}

/*
 * Tries to include the given file.
 */
static bool preprocess_try_include(string_t* path, string_t* filename, token_t* source) {
    char* full_path_cstr = path_join(path, filename);
    FILE* file = fopen(full_path_cstr, "rb");

    if (!file) {
        free(full_path_cstr);
        return false;
    }

    // TODO if this is `#include_next`, walk the lexer stack to make sure we
    // aren't already including this file.

    string_t* full_path_str = string_intern_cstr(full_path_cstr);
    free(full_path_cstr);
    preprocess_include_file(full_path_str, file, source);
    string_deref(full_path_str);
    return true;
}

static bool preprocess_include_search_paths(token_t* source, vector_t* paths) {
    size_t count = vector_count(paths);
    for (size_t i = 0; i < count; ++i) {
        if (preprocess_try_include(vector_at(paths, i), source->value, source)) {
            return true;
        }
    }
    return false;
}

void preprocess_include_search(stream_t* stream, token_t* token) {
    preprocess_prepare_include();
    string_t* filename = token->value;
    bool is_quoted = token->type == token_type_string;

    //trace("#include searching for file: %s\n", filename->bytes);

    // same directory and -iquote are only searched for quoted filenames (GCC's
    // docs for #include_next say it doesn't distinguish between angle brackets
    // and quotes. It's not clear whether we should search for -iquote paths.)
    if (is_quoted) {
        string_t* dir = path_dirname(lexer_current->reader.filename);
        bool found = preprocess_try_include(dir, filename, token);
        string_deref(dir);
        if (found)
            return;
    }

    if (preprocess_include_search_paths(token, &options_include_paths)) return;
    if (preprocess_try_include(STR_DOT, token->value, token)) return;

    fatal_token(token, "Include file not found: %s\n", filename->bytes);
}

/**
 * Runs until the lexer stack is empty.
 */
static void preprocess_run(stream_t* stream) {
    for (;;) {
        token_t* token = stream_peek(stream);
        //trace("\npreprocessing token: "); token_print(token);
        if (token->type == token_type_end) {
            //trace("popping file %s %p\n", file_current->lexer->reader.filename->bytes, (void*)file_current);

            if (file_current->guard_name) {
                if (file_current->guard_state == guard_state_outside) {
                    // Success! The file has a valid include guard. Add it to the table.
                    //trace("Matched include guard pattern on: %s with macro: %s\n", file_current->filename->bytes, file_current->guard_name->bytes);
                    guard_t* guard = malloc(sizeof(guard_t));
                    guard->filename = string_ref(file_current->filename);
                    guard->macro = string_ref(file_current->guard_name);
                    otable_put(guards, guard, string_hash(guard->filename));
                }
            }

            file_delete(file_current);

            // Always end all include files in a newline. (Otherwise if a
            // single-line file is included twice in a row and line directives
            // are disabled the tokens will run together.)
            emit_newline_if_needed();

            // If there are no more files, we're done
            if (vector_is_empty(&files)) {
                file_current = NULL;
                break;
            }

            emit_pragma_file_pop();
            file_current = vector_remove_last(&files);
            lexer_current = file_current->lexer;
            continue;
        }

        if (token->type == token_type_newline) {
            // Newlines are ignored. The emit code adds newlines where needed.
            stream_consume(stream);
        } else if (token->type == token_type_directive) {
            // It's a directive. Parse and handle it
            // TODO let directive parse do this token memory management
            token_ref(token);
            stream_consume(stream);
            directive_parse(stream, token);
            token_deref(token);
        } else {
            // Macro-expand until the next directive.
            macro_expand_stream(stream, NULL, false, false);
        }
    }
}

void preprocess(void) {
    // TODO emit a linemarker for root filename before doing anything

    stream_t stream;
    stream_init(&stream, true, NULL);

    // Parse all force-includes
    for (size_t i = 0; i < vector_count(&options_force_includes); ++i) {
        location_t location;
        location_init_command_line(&location);
        token_t* token = token_new(token_type_alphanumeric,
                vector_at(&options_force_includes, i), &location);
        preprocess_include_search(&stream, token);
        token_deref(token);
        location_destroy(&location);
        preprocess_run(&stream);
    }

    //trace("pushing root file %s\n", options_input_filename);
    string_t* infile = string_intern_cstr(options_input_filename);
    file_current = file_new(infile, NULL, NULL);
    lexer_current = file_current->lexer;
    string_deref(infile);

    //stream_dump_tokens(&stream);
    preprocess_run(&stream);

    assert(vector_is_empty(&files));

    stream_destroy(&stream);
}
