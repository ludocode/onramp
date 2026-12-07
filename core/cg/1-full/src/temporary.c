/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Fraser Heavy Software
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

#include "temporary.h"

#include <stdlib.h>

#include "libo-error.h"
#include "libo-otable.h"
#include "libo-string.h"
#include "libo-util.h"
#include "libo-vector.h"

#define TEMPORARY_IDS_INITIAL_CAPACITY 1024
#define TEMPORARY_NAMES_INITIAL_CAPACITY_BITS 7

// Amount vector is allowed to grow when parsing a new anonymous temporary
#define TEMPORARY_IDS_EXTRA_CAPACITY 128

static vector_t* temporary_ids; // vector of anonymous temporaries
static otable_t* temporary_names; // table of named temporaries

static temporary_t* temporary_new(void) {
    temporary_t* temporary = calloc(1, sizeof(temporary_t));
    temporary->interval_start = TEMPORARY_INTERVAL_INVALID;
    temporary->interval_end = TEMPORARY_INTERVAL_INVALID;
    return temporary;
}

static void temporary_delete(temporary_t* temporary) {
    if (temporary->name_opt) {
        string_deref(temporary->name_opt);
    }
    free(temporary);
}

temporary_t* temporary_new_anonymous(void) {

    // Give it the next id in the vector that doesn't collide with a named
    // temporary. (We have to check names because an anonymous temporary with a
    // number might have been treated as a named temporary before the vector
    // could grow to accomodate it.)
    size_t id = vector_count(temporary_ids);
    for (;;) {
        char cname[16];
        sprintf(cname, "%%%zu", id);
        // TODO it's expensive to create an intern string here, don't need it
        string_t* name = string_intern_cstr(cname);
        uint32_t hash = string_hash(name);

        bool found = false;
        for (void** entry = otable_find(temporary_names, hash); entry;
                entry = otable_collision(temporary_names, entry, hash))
        {
            temporary_t* temporary = (temporary_t*)*entry;
            if (string_equal(temporary->name_opt, name)) {
                // This id is already in use by a named temporary.
                found = true;
                break;
            }
        }
        string_deref(name);

        if (found) {
            ++id;
            continue;
        }

        // This id is not in use.
        break;
    }

    // Append NULLs until the vector is large enough to fit the temporary
    // TODO we need a way to extend a vector
    while (vector_count(temporary_ids) < id) {
        vector_append(temporary_ids, NULL);
    }

    // Create the temporary
    temporary_t* temporary = temporary_new();
    temporary->id = id;
    vector_append(temporary_ids, temporary);
    return temporary;
}

temporary_t* temporary_find_or_create_impl(const char* cname, bool* found) {
    // TODO it's expensive to create an intern string here, usually don't need it
    string_t* name = string_intern_cstr(cname);
    uint32_t hash = string_hash(name);
    //printf("Find or create temporary %s\n", cname);

    // Search the temporary table for a temporary with this name. (We have to
    // search names first because an anonymous temporary with a number might
    // have been treated as a named temporary before the vector could grow to
    // accomodate it.)
    for (void** entry = otable_find(temporary_names, hash); entry;
            entry = otable_collision(temporary_names, entry, hash))
    {
        temporary_t* temporary = (temporary_t*)*entry;
        if (!temporary->name_opt) {
            fatal("unnamed temporary in name table?");
        }
        //printf("Collision chain temporary %p\n", (void*)temporary);
        if (string_equal(temporary->name_opt, name)) {
            //printf("Found named temporary %p %s\n", (void*)temporary, temporary->name_opt->bytes);
            *found = true;
            string_deref(name);
            return temporary;
        }
    }

    // Check if this is an anonymous temporary. If it parses into an integer,
    // we can store it as an id instead of a string so it will use less memory
    // and temporary lookups will be faster.
    if (cname[0] == '%') {
        char* end;
        long sid = strtol(cname + 1, &end, 10);
        if (*end == 0 && sid >= 0) {
            size_t id = (size_t)sid;

            // We have a limit on the growth of the temporary vector. A
            // temporary with a huge number like %2000000000 will be treated as
            // a named temporary.
            if (id <= vector_capacity(temporary_ids) + TEMPORARY_IDS_EXTRA_CAPACITY) {

                // We've found an anonymous temporary that can fit in our
                // vector. We don't need the name anymore.
                string_deref(name);

                // Append NULLs until the vector is large enough to fit the temporary
                // TODO we need a way to extend a vector
                while (vector_count(temporary_ids) < id + 1) {
                    vector_append(temporary_ids, NULL);
                }

                // If the temporary already exists, return it
                temporary_t* temporary = vector_at(temporary_ids, id);
                if (temporary) {
                    //printf("Found anonymous temporary %p %s\n", (void*)temporary, cname);
                    *found = true;
                    return temporary;
                }

                // Create it
                *found = false;
                temporary = temporary_new();
                temporary->id = id;
                vector_set(temporary_ids, id, temporary);
                //printf("Created anonymous temporary %p %s\n", (void*)temporary, cname);
                return temporary;
            }
        }
    }

    // Otherwise this is a new named temporary.
    *found = false;
    temporary_t* temporary = temporary_new();
    temporary->name_opt = name;
    temporary->id = SIZE_MAX;
    //printf("Created named temporary %p %s\n", (void*)temporary, temporary->name_opt->bytes);
    otable_put(temporary_names, temporary, hash);
    return temporary;
}

temporary_t* temporary_find_or_create(const char* cname) {
    bool found;
    return temporary_find_or_create_impl(cname, &found);
}

temporary_t* temporary_create(const char* cname) {
    bool found;
    temporary_t* temporary = temporary_find_or_create_impl(cname, &found);
    if (found) {
        return NULL;
    }
    return temporary;
}

void temporaries_setup(void) {
    temporary_names = otable_new();
    otable_reserve_bits(temporary_names, TEMPORARY_NAMES_INITIAL_CAPACITY_BITS);

    temporary_ids = vector_new();
    vector_reserve(temporary_ids, TEMPORARY_IDS_INITIAL_CAPACITY);
}

void temporaries_teardown(void) {
    temporaries_clear();
    otable_delete(temporary_names);
    vector_delete(temporary_ids);
}

void temporaries_clear(void) {

    // Delete all named temporaries
    for (void** entry = otable_begin(temporary_names); entry;
            entry = otable_next(temporary_names, entry))
    {
        temporary_delete((temporary_t*)*entry);
    }
    otable_remove_all(temporary_names);

    // Delete all anonymous temporaries
    size_t count = vector_count(temporary_ids);
    for (size_t i = 0; i < count; ++i) {
        temporary_t* temporary = vector_at(temporary_ids, i);
        if (temporary) {
            temporary_delete(temporary);
        }
    }
    vector_remove_all(temporary_ids);
}

void temporaries_list_all(vector_t* all_temporaries) {
    assert(vector_is_empty(all_temporaries));

    vector_reserve(all_temporaries,
            vector_count(temporary_ids) + otable_count(temporary_names));

    // Append all named temporaries
    for (void** entry = otable_begin(temporary_names); entry;
            entry = otable_next(temporary_names, entry))
    {
        vector_append(all_temporaries, *entry);
    }

    // Append all anonymous temporaries
    size_t count = vector_count(temporary_ids);
    for (size_t i = 0; i < count; ++i) {
        temporary_t* temporary = vector_at(temporary_ids, i);
        if (temporary) {
            vector_append(all_temporaries, temporary);
        }
    }
}

int temporary_compare_live_interval(const void* vleft, const void* vright) {
    const temporary_t* left = *(const temporary_t**)vleft;
    const temporary_t* right = *(const temporary_t**)vright;
    //printf("left %s %zu-%zu\n", left->name->bytes, left->interval_start, left->interval_end);
    //printf("right %s %zu-%zu\n", right->name->bytes, right->interval_start, right->interval_end);

    // Lowest start index comes first.
    if (left->interval_start < right->interval_start) {
        return -1;
    }
    if (left->interval_start > right->interval_start) {
        return 1;
    }

    // Otherwise it doesn't matter.
    return 0;
}

void temporaries_print_table(otable_t* table) {
    if (otable_is_empty(table)) {
        fputs(" (none)", stdout);
        return;
    }

    for (void** entry = otable_begin(table); entry;
            entry = otable_next(table, entry))
    {
        temporary_t* temporary = *entry;
        putchar(' ');
        if (temporary->name_opt) {
            fputs(temporary->name_opt->bytes, stdout);
        } else {
            fputc('%', stdout);
            fputd((int)temporary->id, stdout);
        }
    }
}
