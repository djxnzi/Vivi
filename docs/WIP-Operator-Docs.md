# THIS IS A WIP - THIS IS A WIP - THIS IS A WIP

Below is a table with most operators available in Vivi. For example usage, `(foo)` represents something that is optional, `<bar>` represents something that is required.

## Variable Declaration

| Operator | Function                       | Example usage              | Additional notes                                                                                                       |
|----------|--------------------------------|----------------------------|------------------------------------------------------------------------------------------------------------------------|
| `:=`     | Declares a mutable variable    | `(type) <name> := (value)` | Assumes the `(type)` based on `(value)`, if `(type)` is not provided. If `(value)` is not provided, it will be `null`. |
| `::`     | Declares an immutable variable | `(type) <name> := (value)` | Same as the above `:=`, but attempting to reassign this variable will result in an error.                              |


## Variable Modification

| Operator | Function                       | Example usage              | Additional notes                                                                        |
|----------|--------------------------------|----------------------------|-----------------------------------------------------------------------------------------|
| `=`      | Reassigns a mutable variable   | `<name> = (type) (value)`  | Will result in an error if `<name>` has already been assigned to an immutable variable. |
| `+=`     | Placeholder                    | Placeholder                | Placeholder                                                                             |
| `-=`     | Placeholder                    | Placeholder                | Placeholder                                                                             |
| `*=`     | Placeholder                    | Placeholder                | Placeholder                                                                             |
| `/=`     | Placeholder                    | Placeholder                | Placeholder                                                                             |
| `%=`     | Placeholder                    | Placeholder                | Placeholder                                                                             |
| `++`     | Placeholder                    | Placeholder                | Placeholder                                                                             |
| `--`     | Placeholder                    | Placeholder                | Placeholder                                                                             |
| `~=`     | Placeholder                    | Placeholder                | Placeholder                                                                             |

## Basic Operators

| Operator | Function                        | Example usage          | Additional notes    |
|----------|---------------------------------|------------------------|---------------------|
| `in`     | Checks if a value is in a list. | `<variable> in <list>` | -                   |
| `not`    | Inverts a boolean.              | Placeholder            | Alternative: `!`    |
| `and`    | Placeholder                     | Placeholder            | Alternative: `&&`   |
| `or`     | Placeholder                     | Placeholder            | Alternative: `\|\|` |


## Comparison

| Operator | Function            | Example usage           | Additional notes                                                                        |
|----------|---------------------|-------------------------|-----------------------------------------------------------------------------------------|
| `==`     | Equals              | `<foo> == <bar>`        | Returns `true` if the values are equal, and `false` otherwise. Not limited to booleans. |
| `!=`     | Not Equals          | `<foo> != <bar>`        | Functionally equivalent to running the above through a NOT gate.                        |
| `<`      | Placeholder         | Placeholder             | Placeholder                                                                             |
| `<=`     | Placeholder         | Placeholder             | Placeholder                                                                             |
| `>`      | Placeholder         | Placeholder             | Placeholder                                                                             |
| `>=`     | Placeholder         | Placeholder             | Placeholder                                                                             |
| `? :`    | Ternary Conditional | `<foo> ? <bar> : <bat>` | Returns `<bar>` if `<foo>` is `true` and `<bat>` if `false`.                            |


## Math

| Operator | Function       | Example usage   | Additional notes                                                                              |
|----------|----------------|-----------------|-----------------------------------------------------------------------------------------------|
| `+`      | Addition       | `<foo> + <bar>` | Returns the sum of `<foo>` and `<bar>`                                                        |
| `-`      | Subtraction    | `<foo> - <bar>` | Returns the difference of `<foo>` and `<bar>`                                                 |
| `*`      | Multiplication | `<foo> * <bar>` | Returns the product of `<foo>` and `<bar>`                                                    |
| `/`      | Division       | `<foo> / <bar>` | Returns the quotient of `<foo>` and `<bar>`. Can be unstable if `<bar>` equals 0.             |
| `%`      | Modulus        | `<foo> % <bar>` | Returns the remainder after dividing `<foo>` by `<bar>`. Can be unstable if `<bar>` equals 0. |


# Bitwise

| Operator | Name                | Example usage | Additional notes |
|----------|---------------------|---------------|------------------|
| `&`      | Placeholder         | Placeholder   | Placeholder      |
| `^`      | Placeholder         | Placeholder   | Placeholder      |
| `\|`     | Placeholder         | Placeholder   | Placeholder      |
| `<<`     | Placeholder         | Placeholder   | Placeholder      |
| `>>`     | Placeholder         | Placeholder   | Placeholder      |
| `~`      | Placeholder         | Placeholder   | Placeholder      |
