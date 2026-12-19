/* balatroOGX stub: the upstream file generates per-target names and aliases.
   Here every routine is named b360_<name> and no aliases are made. */
#ifndef MATH_ENTRY_H
#define MATH_ENTRY_H
#define MATH_NAME(scope, accuracy, type, name) b360_##name
#define MATH_ALIAS(family, target, symbol)
#define MATH_HIDDEN_ALIAS(family, target, symbol)
#define MATH_GNU_ALIAS(family, target, symbol)
#endif
