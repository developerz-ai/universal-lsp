// Exercise the generated Astro scanner's tag helpers with ordinary tag values.
#include <tag.h>

bool ulsp_astro_tag_name_cases(void);

bool ulsp_astro_tag_name_cases(void) {
    const String empty = {0};
    char div_text[] = "div";
    char custom_text[] = "widget";
    char different_text[] = "gadget";
    const String div = {.contents = div_text, .size = sizeof(div_text) - 1};
    const Tag anonymous = {.type = CUSTOM};
    const Tag widget = {
        .type = CUSTOM,
        .custom_tag_name = {.contents = custom_text, .size = sizeof(custom_text) - 1}};
    const Tag gadget = {
        .type = CUSTOM,
        .custom_tag_name = {.contents = different_text, .size = sizeof(different_text) - 1}};
    return tag_type_for_name(&empty) == CUSTOM && tag_type_for_name(&div) == DIV &&
           tag_type_for_name(&widget.custom_tag_name) == CUSTOM && tag_eq(&anonymous, &anonymous) &&
           !tag_eq(&anonymous, &widget) && tag_eq(&widget, &widget) && !tag_eq(&widget, &gadget);
}
