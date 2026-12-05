#include <stdio.h>

#include "app.h"
#include "cli.h"
#include "errors.h"
#include "version.h"

int main(int argc, char **argv)
{
    struct options opt;
    int parsed = cli_parse(argc, argv, &opt);
    if (parsed > 0)
        return 0;
    if (parsed < 0)
        return 2;

    if (opt.print_caps)
        return app_print_caps(&opt);

    int err = app_run(&opt);
    if (err) {
        fprintf(stderr, TV_NAME ": %s\n", tv_strerror(err));
        return 1;
    }
    return 0;
}
