#ifndef ERHAI_ACPI_TABLES_H
#define ERHAI_ACPI_TABLES_H

#include <IndustryStandard/Acpi64.h>

#define ERHAI_ACPI_HEADER(Signature, Type, Revision) \
  { Signature, sizeof (Type), Revision, 0, {'O', 'N', 'E', 'P', 'L', 'S'}, \
    SIGNATURE_64 ('E', 'R', 'H', 'A', 'I', ' ', ' ', ' '), 1, \
    SIGNATURE_32 ('C', 'C', ' ', ' '), 1 }

#endif
