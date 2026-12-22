/* Host-side tests for the list's short values (src/app/value_short.c). */

#include "../src/app/value_short.h"

#include <stdio.h>
#include <string.h>

static int failures = 0;

static void is(const char* in, const char* want) {
    char out[32];
    wmbus_value_short(in, out, sizeof(out));
    int ok = strcmp(out, want) == 0;
    printf("%s \"%s\" -> \"%s\"\n", ok ? "ok  " : "FAIL", in, out);
    if(!ok) failures++;
}

int main(void) {
    is("4260000 Wh", "4260 kWh");
    is("15310 kWh", "15.3 MWh");
    is("208.461 m^3", "208.4 m3");
    is("381.6 m3", "381.6 m3");
    is("11.42 m^3", "11.42 m3");
    is("1.065 m^3", "1.065 m3");
    is("0.005 m^3", "0.005 m3");
    is("1234.567 m^3", "1234 m3");
    is("99999.999 m^3", "99999 m3");
    is("999 Wh", "999 Wh");
    is("17000 Wh", "17 kWh");
    is("1279 Wh", "1.27 kWh");
    is("9999 kWh", "9999 kWh");
    is("10000 kWh", "10 MWh");
    is("12345678 Wh", "12.3 MWh");
    is("1234567 kWh", "1234 MWh");
    is("15310.5 kWh", "15.3 MWh");
    is("-12.345 m^3", "-12.3 m3");
    is("0007 u", "7 u");
    is("3 u", "3 u");
    is("21.5 C", "21.5 C");
    is("1.234 m^3/h", "1.2 m3/h");
    /* Not a number with a unit: copied. */
    is("", "");
    is("OK", "OK");
    is("-", "-");
    is("1,234 m3", "1,234 m3");
    is("2026-12-21", "2026-12-21");
    is("12", "12");
    is("5 ", "5 ");
    is(".5 m3", ".5 m3");
    is("1.2.3 m3", "1.2.3 m3");
    is("1234567890123456789012345 Wh", "1234567890123456789012345 Wh");

    char tiny[5];
    wmbus_value_short("381.6 m3", tiny, sizeof(tiny));
    int ok = strcmp(tiny, "381.") == 0;
    printf("%s small buffer is cut and terminated\n", ok ? "ok  " : "FAIL");
    if(!ok) failures++;
    wmbus_value_short("381.6 m3", tiny, 0);

    if(failures) {
        printf("%d failure(s)\n", failures);
        return 1;
    }
    printf("all value_short tests passed\n");
    return 0;
}
