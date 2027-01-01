// HUC compiler messages. Run python3 tools/diagnostics.py --check after edits.
// The record name gives the public code, with hyphens in place of underscores.
// Named fields are substituted once. Source ranges belong to each occurrence.

class Message<string kind, string text> {
  string Code = !subst("_", "-", NAME);
  string Kind = kind;
  string Text = text;
  string Phase = "Shared";
}

class Note<string text> : Message<"Note", text>;

class Diagnostic<string kind, string text, list<Note> notes>
    : Message<kind, text> {
  // Possible supporting evidence. Emit only notes that apply to this site.
  list<Note> Notes = notes;
}

class Error<string text, list<Note> notes = []>
    : Diagnostic<"Error", text, notes>;
class DefaultWarning<string text, list<Note> notes = []>
    : Diagnostic<"DefaultWarning", text, notes>;
class RecommendedWarning<string text, list<Note> notes = []>
    : Diagnostic<"RecommendedWarning", text, notes>;
class OptionalWarning<string text, list<Note> notes = []>
    : Diagnostic<"OptionalWarning", text, notes>;

// Related locations
def note_case : Note<
    "this case covers {value}">;
def note_declaration : Note<
    "'{name}' was declared here">;
def note_target_alias : Note<
    "'{alias}' is '{type}' on this target">;
def note_candidate : Note<
    "candidate '{signature}' {reason}">;
def note_required_type : Note<
    "'{type}' is required here">;
def note_import : Note<
    "'{module}' was imported here">;
def note_guard : Note<
    "'{operator}' can skip this operand">;
def note_moved : Note<
    "'{place}' was moved here">;
def note_ended : Note<
    "the lifetime of '{place}' ended here">;
def note_cleanup : Note<
    "'{place}' is scheduled for cleanup here">;
def note_branch : Note<
    "'{place}' may be inactive on this path">;
def note_call : Note<
    "'{caller}' calls '{callee}' here">;
def note_storage : Note<
    "'{slot}' provides {bytes} bytes with alignment {alignment}">;
def note_capacity : Note<
    "{required} bytes are required but only {remaining} remain">;
def note_alignment : Note<
    "offset {offset} cannot provide the required alignment of {alignment} " #
    "bytes">;
def note_return : Note<
    "storage for '{place}' expires when this call returns">;
def note_result : Note<
    "the call reserves '{place}' for its result">;
def note_source : Note<
    "the original operation is here">;
def note_c_macro : Note<
    "'{name}' is a C macro. Publish it as a C entity or use a helper">;
def note_member_unavailable : Note<
    "'{type}' has no usable '{member}' because {reason}">;
def note_active_flag : Note<
    "this writes the active flag of '{place}' without changing its lifetime">;

// Origins and evaluation notes
let Phase = "Staging" in {
def note_specialization : Note<
    "while preparing '{specialization}'">;
def note_insertion : Note<
    "code inserted here by '{builder}'">;
def note_generated : Note<
    "corresponding output is at {location}">;
def note_evaluation : Note<
    "while evaluating '{call}'">;
def note_frames : Note<
    "{count} intervening frames omitted">;
def note_dependency : Note<
    "'{request}' requires '{dependency}' here">;
def note_allocation : Note<
    "storage allocated here for {count} elements of '{type}'">;
}

// Default warnings
def warn_self_address : DefaultWarning<
    "address of '{place}' may become stale when '{type}' moves",
    [note_declaration]>;
def warn_result_alias : DefaultWarning<
    "'{callee}' receives an independent pointer to its result slot " #
    "'{place}'",
    [note_result]>;
def warn_global_order : DefaultWarning<
    "initializer of '{global}' may reach '{later}' before its " #
    "initialization",
    [note_call, note_declaration]>;
def warn_byte_slot : DefaultWarning<
    "cannot access '{type}' at byte offset {offset} in '{slot}'",
    [note_storage, note_capacity, note_alignment]>;
def warn_return_local_address : DefaultWarning<
    "address of '{place}' will outlive its storage if returned",
    [note_return, note_source]>;
def warn_discarded_value : DefaultWarning<
    "the result of {expression} is discarded">;

// Other warnings
def warn_undefined_operation : RecommendedWarning<
    "{reason} has undefined behavior">;
def warn_array_bounds : RecommendedWarning<
    "index {index} is outside the valid range {range} for '{array}'",
    [note_declaration]>;
def warn_conditional_move : RecommendedWarning<
    "conditional expression consumes '{place}' only to observe or discard " #
    "it",
    [note_moved, note_branch]>;
def warn_drop_base : RecommendedWarning<
    "destroying through '{base}*' can skip derived cleanup",
    [note_declaration]>;
def warn_init_base : RecommendedWarning<
    "constructing '{base}' here ends the enclosing virtual object",
    [note_source]>;

// Optional warnings
def warn_null_dereference : OptionalWarning<
    "'{pointer}' may be null here",
    [note_source, note_branch]>;
def warn_shallow_copy : OptionalWarning<
    "copy of '{type}' may duplicate ownership of '{resource}'",
    [note_declaration]>;
def warn_constant_comparison : OptionalWarning<
    "'{comparison}' is always {result} for '{type}'">;

// Source and syntax
def err_encoding : Error<
    "invalid UTF-8 at byte {offset}">;
def err_token : Error<
    "unexpected character '{character}'">;
def err_unterminated : Error<
    "unterminated {construct}",
    [note_source]>;
def err_invalid_number : Error<
    "invalid {base} literal '{literal}'">;
def err_digit_separator : Error<
    "digit separator must be between two {base} digits">;
def err_literal_spelling : Error<
    "invalid {kind} literal at '{spelling}'">;
def err_expected : Error<
    "expected {expected} before {token}",
    [note_source]>;
def err_reserved_name : Error<
    "'{name}' cannot be used as {role}">;
def err_this : Error<
    "'this' is reserved, use 'self' for a method receiver">;
def err_runtime_syntax : Error<
    "'{token}' is unavailable in runtime source">;
def err_directive : Error<
    "preprocessor directive '{directive}' is only valid inside a C block">;
def err_intrinsic_name : Error<
    "'{name}' is a compiler intrinsic and cannot be used as {role}">;
def err_intrinsic_arguments : Error<
    "'{name}' expects {expected} but received {actual}">;
def err_nesting_limit : Error<
    "{construct} nesting exceeds the limit of {limit}">;

// Modules and declarations
def err_module_header : Error<
    "expected a module declaration at the start of '{file}'">;
def err_module_not_found : Error<
    "cannot find source for module '{module}'",
    [note_import]>;
def err_module_identity : Error<
    "conflicting providers for module '{module}'",
    [note_import]>;
def err_module_section : Error<
    "file '{file}' cannot open namespace '{module}'",
    [note_declaration]>;
def err_late_import : Error<
    "import of '{module}' must be in the initial import block">;
def err_duplicate_import : Error<
    "module '{module}' was already imported in this file",
    [note_import]>;
def err_import_alias : Error<
    "import alias '{alias}' conflicts with '{name}'",
    [note_import]>;
def err_import_cycle : Error<
    "import of '{module}' closes a cycle",
    [note_import]>;
def err_module_hidden : Error<
    "module '{module}' is not visible here",
    [note_import]>;
def err_private_name : Error<
    "'{name}' is private to '{file}'",
    [note_declaration]>;
def err_unknown_name : Error<
    "no declaration of '{name}' is visible here">;
def err_duplicate_name : Error<
    "'{name}' is already defined in this scope",
    [note_declaration, note_target_alias]>;
def err_forward_mismatch : Error<
    "definition of '{name}' disagrees with its declaration in {part}",
    [note_declaration]>;
def err_forward_attribute : Error<
    "attribute '{attribute}' is not allowed on this forward declaration",
    [note_declaration]>;
def err_missing_definition : Error<
    "'{name}' was declared but has no required definition",
    [note_declaration]>;
def err_entry_point : Error<
    "executable root '{module}' requires exactly one 'fn main() -> i32'",
    [note_declaration]>;
def err_global_startup : Error<
    "global '{name}' needs {operation} but this build has no 'main'",
    [note_declaration]>;

// Order and lifetime
def err_guarded_old : Error<
    "'old' cannot appear inside the {operand} of '{operator}'",
    [note_guard]>;
def err_old_position : Error<
    "'old' must begin a parenthesized expression or the sole argument of a " #
    "call">;
def err_old_nested : Error<
    "'old' cannot occur inside another 'old' operand",
    [note_source]>;
def err_old_void : Error<
    "'old' requires a value, but '{expression}' returns void">;
def err_inactive_root : Error<
    "cannot {operation} '{place}' while it is {state}",
    [note_moved, note_ended, note_active_flag, note_branch, note_declaration]>;
def err_partial_object : Error<
    "cannot {operation} '{place}' while '{part}' is {state}",
    [note_moved, note_ended, note_active_flag, note_branch, note_declaration]>;
def err_empty_slot : Error<
    "cannot {operation} '{place}' because {reason}",
    [note_moved, note_ended]>;
def err_destination_root : Error<
    "'{root}' must stay active until the store to '{destination}' completes",
    [note_moved, note_ended, note_active_flag, note_branch, note_declaration]>;
def err_receiver_moved : Error<
    "the move of '{root}' overlaps the borrowed receiver",
    [note_moved, note_source]>;
def err_argument_address : Error<
    "this address overlaps the move of '{root}' in the same call",
    [note_moved, note_source]>;
def err_fixed_move : Error<
    "cannot move '{place}' from a fixed or read-only source",
    [note_declaration]>;
def err_nonrelocatable : Error<
    "cannot relocate an existing value of type '{type}'",
    [note_declaration, note_required_type]>;
def err_copy_unavailable : Error<
    "'{type}' does not support 'copy'",
    [note_declaration, note_member_unavailable]>;
def err_take_place : Error<
    "'take' requires an existing place">;
def err_take_default : Error<
    "'take' cannot rebuild '{place}' because '{type}' has no default " #
    "initializer",
    [note_declaration, note_member_unavailable]>;
def err_drop_target : Error<
    "'drop' requires a mutable local, by-value parameter or direct field",
    [note_declaration]>;
def err_active_target : Error<
    "a writable active flag requires a mutable local, by-value parameter " #
    "or direct field",
    [note_declaration]>;
def err_active_form : Error<
    "the active flag accepts only a statement assigning literal true or " #
    "false">;
def err_noinit : Error<
    "'noinit' cannot be used on {target}",
    [note_declaration]>;
def err_fixed_reinit : Error<
    "fixed local '{name}' may already have a value",
    [note_branch, note_source]>;
def err_storage_pointer : Error<
    "'{operation}' requires a writable pointer to a complete object, found " #
    "'{type}'",
    [note_declaration]>;
def err_result_declaration : Error<
    "'{name}' cannot be a result local because {reason}",
    [note_required_type]>;
def err_result_overlap : Error<
    "result local '{name}' overlaps the scope of '{other}'",
    [note_declaration]>;
def err_result_return : Error<
    "return must name the in-scope result local '{name}'",
    [note_declaration]>;

// Constant initializers
def err_constant_conversion : Error<
    "cannot convert {value} to '{type}' during constant evaluation">;
def err_constant_index : Error<
    "index {index} is outside {range} in a constant address">;
def err_constant_operation : Error<
    "{reason} during constant evaluation of '{operation}'">;
def err_global_self_read : Error<
    "global '{name}' cannot be read in its own initializer",
    [note_declaration]>;

// Types and expressions
def err_bit_as_size : Error<
    "'bit_as' requires equal sizes, but '{source}' has size {source_size} " #
    "and '{target}' has size {target_size}">;
def err_offset_field : Error<
    "cannot use '{name}' in 'offset_of' on '{type}': {reason}",
    [note_declaration]>;
def err_enum_value : Error<
    "value {value} of '{name}' is already named '{original}'",
    [note_declaration]>;
def err_enum_member : Error<
    "value {value} names no member of '{type}'",
    [note_declaration]>;
def err_object_type : Error<
    "'{type}' cannot be used as {role}",
    [note_declaration]>;
def err_incomplete_type : Error<
    "'{operation}' requires the complete type '{type}'",
    [note_declaration]>;
def err_recursive_layout : Error<
    "'{type}' contains itself through '{path}'",
    [note_declaration]>;
def err_type_mismatch : Error<
    "cannot use '{actual}' where '{expected}' is required",
    [note_required_type]>;
def err_void_value : Error<
    "'{operation}' returns void and cannot supply a value">;
def err_literal_kind : Error<
    "cannot use this {kind} literal as '{type}'",
    [note_required_type]>;
def err_literal_range : Error<
    "value {value} does not fit '{type}'",
    [note_required_type]>;
def err_literal_division : Error<
    "the divisor of '{operator}' is zero">;
def err_literal_shift : Error<
    "shift count {amount} is outside 0 through {last}, the range for {operand}">;
def err_common_type : Error<
    "'{left}' and '{right}' have no common type for '{operator}'">;
def err_operator : Error<
    "'{operator}' cannot be applied to {operands}">;
def err_condition : Error<
    "expected a boolean condition, found '{type}'">;
def err_not_place : Error<
    "'{operation}' needs an addressable data place">;
def err_read_only : Error<
    "cannot modify '{place}' through {access}",
    [note_declaration]>;
def err_pointer_conversion : Error<
    "cannot bind '{source}' to '{target}' without changing access or " #
    "pointee type",
    [note_required_type]>;
def err_cast : Error<
    "'as' cannot convert '{source}' to '{target}'">;
def err_pointer_cast : Error<
    "'ptr_as' cannot convert '{source}' to '{target}'">;
def err_member_access : Error<
    "use '{expected}' to access '{member}' on '{type}'">;
def err_unknown_member : Error<
    "'{type}' has no visible member named '{member}'",
    [note_declaration]>;
def err_array_count : Error<
    "array length {count} must be a positive integer literal">;
def err_array_index : Error<
    "cannot index '{type}' with '{index_type}'">;
def err_array_literal : Error<
    "array literal does not match '{type}' because {reason}",
    [note_required_type]>;
def err_layout_size : Error<
    "layout of '{type}' exceeds the object size limit of {limit} bytes",
    [note_declaration]>;
def err_layout_query : Error<
    "'{query}' requires one complete runtime object type">;

// Control flow and calls
def err_unknown_label : Error<
    "no label named '{name}' is visible here">;
def err_loop_target : Error<
    "label '{name}' must name a loop enclosing this '{statement}'",
    [note_declaration]>;
def err_multiple_labels : Error<
    "a statement can have only one label",
    [note_declaration]>;
def err_label_shadow : Error<
    "label '{name}' shadows a label in an enclosing block",
    [note_declaration]>;
def err_jump_binding : Error<
    "jump to '{label}' skips the declaration of '{name}'",
    [note_declaration]>;
def err_switch_coverage : Error<
    "switch does not cover {missing} and has no 'else'">;
def err_duplicate_case : Error<
    "case value {value} is already covered",
    [note_case]>;
def err_case_value : Error<
    "'{value}' cannot be a case value for '{type}'">;
def err_binding_syntax : Error<
    "expected a declaration of the form 'let name: Type'">;
def err_initializer_required : Error<
    "fixed binding '{name}' requires an initializer",
    [note_declaration]>;
def err_assignment_target : Error<
    "cannot assign to '{expression}'">;
def err_block_required : Error<
    "expected a braced body after '{construct}'">;
def err_for_header : Error<
    "expected a three-part 'for' header with two semicolons">;
def err_loop_control : Error<
    "'{statement}' has no enclosing loop">;
def err_return : Error<
    "cannot return {value} from a function returning '{type}'",
    [note_required_type]>;
def err_fallthrough : Error<
    "function '{name}' can reach its end without {requirement}",
    [note_declaration]>;
def err_not_callable : Error<
    "'{expression}' has type '{type}' and cannot be called",
    [note_declaration]>;
def err_call_arity : Error<
    "'{callee}' expects {expected} arguments but received {actual}",
    [note_declaration]>;
def err_no_match : Error<
    "no matching {kind} for '{call}'",
    [note_candidate, note_required_type]>;
def err_ambiguous_call : Error<
    "call to '{callee}' is ambiguous",
    [note_candidate]>;
def err_function_type : Error<
    "invalid function type '{type}' because {reason}">;
def err_function_value : Error<
    "'{name}' cannot be used as a function value",
    [note_declaration]>;
def err_function_signature : Error<
    "function type '{actual}' does not match '{expected}'",
    [note_required_type, note_declaration]>;
def err_virtual_slot : Error<
    "invalid virtual function slot for '{name}' because {reason}",
    [note_declaration]>;
def err_function_comparison : Error<
    "cannot compare '{left}' with '{right}' using '{operator}'">;

// Lifecycle methods
def err_impl_target : Error<
    "cannot define methods for '{type}' in this 'impl'",
    [note_declaration]>;
def err_impl_member : Error<
    "'{member}' cannot be introduced by this 'impl'",
    [note_declaration]>;
def err_receiver : Error<
    "invalid receiver for '{method}', expected {expected}",
    [note_declaration]>;
def err_init_signature : Error<
    "'init' must borrow a writable receiver and declare no result type">;
def err_missing_init : Error<
    "'{type}' has no initializer for {use}",
    [note_declaration, note_member_unavailable]>;
def err_field_initializer : Error<
    "initializer of '{type}' leaves fixed field '{field}' uninitialized",
    [note_declaration]>;
def err_init_entry : Error<
    "invalid initializer entry for '{field}' because {reason}",
    [note_declaration, note_source]>;
def err_fieldwise_form : Error<
    "fieldwise '{member}' must be a complete declaration in the structure " #
    "body",
    [note_declaration]>;
def err_fieldwise_parameter : Error<
    "fieldwise parameter '{parameter}' must name an earlier field in " #
    "declaration order",
    [note_declaration]>;
def err_fieldwise_mut : Error<
    "fieldwise parameter '{parameter}' cannot have 'mut' on its name">;
def err_fieldwise_type : Error<
    "parameter '{parameter}' of type '{source}' cannot initialize field " #
    "type '{target}'",
    [note_declaration, note_required_type]>;
def err_copy_signature : Error<
    "'copy' must have the signature 'fn copy(&self) -> {type}'",
    [note_declaration]>;
def err_nocopy_method : Error<
    "'{type}' forbids copying and cannot declare 'copy'",
    [note_declaration]>;
def err_fieldwise_copy : Error<
    "fieldwise copy of '{type}' cannot copy '{part}'",
    [note_declaration]>;
def err_drop_signature : Error<
    "'drop' must have the signature 'fn drop(&mut self) -> void'",
    [note_declaration]>;
def err_lifecycle_call : Error<
    "cannot call lifecycle method '{name}' directly",
    [note_declaration]>;
def err_relocation_hook : Error<
    "'{operation}' cannot customize relocation or assignment">;

// Layout and attributes
def err_unknown_attribute : Error<
    "unknown attribute '{name}'">;
def err_attribute_target : Error<
    "'{name}' does not apply to {target}">;
def err_attribute_conflict : Error<
    "'{attribute}' conflicts with '{other}' on this declaration",
    [note_source]>;
def err_attribute_argument : Error<
    "'{name}' expects {expected}, found {actual}">;
def err_alignment : Error<
    "alignment {requested} is invalid for '{type}' on {target}",
    [note_declaration]>;
def err_pack_alignment : Error<
    "packing to {cap} bytes would lower the explicit alignment of '{field}'",
    [note_declaration]>;
def err_packed_field : Error<
    "cannot {operation} under-aligned place '{field}'",
    [note_declaration]>;
def err_bit_field : Error<
    "invalid bit-field '{field}' because {reason}",
    [note_declaration]>;
def err_bit_field_address : Error<
    "bit-field '{field}' has no address",
    [note_declaration]>;
def err_inline_required : Error<
    "direct call to '{function}' cannot satisfy 'inline'",
    [note_declaration]>;
def err_kernel_declaration : Error<
    "invalid GPU kernel '{name}' because {reason}">;
def err_kernel_call : Error<
    "GPU kernel '{name}' must be launched through the GPU library",
    [note_declaration]>;

// Inheritance and dispatch
def err_base_type : Error<
    "'{type}' cannot be a base of '{derived}' because {reason}",
    [note_declaration]>;
def err_hierarchy_attribute : Error<
    "'{attribute}' is invalid in this hierarchy",
    [note_declaration]>;
def err_inherited_name : Error<
    "'{name}' would hide an inherited member",
    [note_declaration]>;
def err_base_entry : Error<
    "base initialization of '{type}' must be the first unnamed entry",
    [note_declaration]>;
def err_base_conversion : Error<
    "converting '{derived}' to a '{base}' value requires an explicit cast",
    [note_required_type]>;
def err_invalid_slice : Error<
    "cannot form a '{base}' value from '{source}' because {reason}",
    [note_declaration]>;
def err_virtual_member : Error<
    "'{method}' cannot be declared {attribute} here",
    [note_declaration]>;
def err_override : Error<
    "'{method}' does not match an inherited virtual method",
    [note_declaration]>;
def err_missing_override : Error<
    "overriding '{method}' requires 'override'",
    [note_declaration]>;
def err_virtual_drop : Error<
    "invalid virtual destruction declaration on '{type}'",
    [note_declaration]>;
def err_abstract_body : Error<
    "abstract method '{name}' cannot have a body",
    [note_declaration]>;
def err_abstract_leaf : Error<
    "leaf '{type}' does not implement '{method}'",
    [note_declaration]>;
def err_abstract_value : Error<
    "'{type}' is abstract and cannot supply a whole value here",
    [note_declaration]>;
def err_abstract_call : Error<
    "'{method}' has no implementation in '{type}'",
    [note_declaration]>;
def err_qualified_method : Error<
    "'{qualifier}' cannot qualify this member access">;
def err_virtual_table_limit : Error<
    "virtual table entry for '{method}' exceeds the slot encoding limit",
    [note_declaration]>;

// C integration
def err_c_block : Error<
    "invalid C block because {reason}">;
def err_c_module_import : Error<
    "'{directive}' cannot load a module here">;
def err_c_macro_conflict : Error<
    "conflicting definitions of C macro '{name}'",
    [note_import, note_declaration]>;
def err_c_name : Error<
    "unknown C entity '{name}'",
    [note_c_macro, note_declaration]>;
def err_c_incomplete : Error<
    "C type '{type}' is incomplete at this use",
    [note_declaration]>;
def err_c_conflict : Error<
    "incompatible C declarations of '{name}' in module '{module}'",
    [note_declaration, note_import]>;
def err_c_tag : Error<
    "C tag spelling '{name}' conflicts with an ordinary C name",
    [note_declaration]>;
def err_c_static_owner : Error<
    "C entity '{name}' is private to the C unit of '{module}'",
    [note_declaration, note_import]>;
def err_c_static_definition : Error<
    "used static C function '{name}' has no definition in its unit",
    [note_declaration]>;
def err_c_type : Error<
    "cannot represent C type '{type}' for {operation}",
    [note_declaration]>;
def err_c_volatile : Error<
    "'{operation}' requires a pointer to a supported scalar type">;
def err_c_variadic : Error<
    "C variadic argument {index} cannot have type '{type}'">;
def err_c_returns_twice : Error<
    "cannot call '{name}' from HUC because it may return twice",
    [note_declaration]>;
def err_c_convention : Error<
    "'callconv(c)' cannot apply to '{name}'",
    [note_declaration]>;
def err_c_signature : Error<
    "'{type}' cannot cross this C-ABI signature at {position}",
    [note_declaration]>;
def err_c_callback : Error<
    "'{function}' does not match C callback type '{expected}'",
    [note_required_type, note_declaration]>;
def err_c_prototype : Error<
    "C declaration of '{name}' disagrees with the exported definition in " #
    "{part}",
    [note_declaration]>;
def err_export : Error<
    "cannot export '{name}' because {reason}",
    [note_declaration]>;

// Build messages
let Phase = "Build" in {
def err_input : Error<
    "cannot read '{path}' because {reason}",
    [note_import]>;
def err_output : Error<
    "cannot write '{path}' because {reason}">;
def err_unsupported : Error<
    "'{feature}' is unavailable for {configuration}",
    [note_source]>;
def err_target_layout : Error<
    "incompatible target layout for '{item}' on {target}">;
def err_floating_mode : Error<
    "{target} cannot implement the requested floating-point mode '{mode}'">;
def err_c_input_changed : Error<
    "C input '{input}' changed since staging">;
def err_c_frontend : Error<
    "C frontend failed while processing '{unit}'">;
def err_code_generation : Error<
    "code generation failed for '{item}' on {target}",
    [note_source]>;
def err_link : Error<
    "linking '{output}' failed",
    [note_declaration]>;
}

// Operations in the evaluator
let Phase = "Evaluator" in {
def err_user : Error<
    "{message}",
    [note_evaluation, note_specialization]>;
def err_eval_enum : Error<
    "value {value} names no member of '{type}' during compiler execution",
    [note_evaluation]>;
def err_eval_panic : Error<
    "evaluated code would cause a fatal runtime error",
    [note_evaluation]>;
def err_eval_runtime : Error<
    "cannot {operation} runtime storage '{place}' during compiler execution",
    [note_declaration, note_evaluation]>;
def err_eval_body : Error<
    "cannot evaluate '{callee}' without an available HUC definition",
    [note_declaration, note_evaluation]>;
def err_eval_unsupported : Error<
    "'{operation}' is unavailable during compiler execution",
    [note_evaluation]>;
def err_eval_volatile : Error<
    "cannot perform a volatile access during compiler execution",
    [note_evaluation]>;
def err_eval_address : Error<
    "cannot observe the numeric address of '{place}' during compiler " #
    "execution",
    [note_evaluation]>;
def err_eval_representation : Error<
    "cannot inspect the byte representation of '{type}' during compiler " #
    "execution",
    [note_evaluation]>;
def err_eval_staged_position : Error<
    "'{intrinsic}' has no value until the staged file is written",
    [note_evaluation]>;
def err_eval_overflow : Error<
    "{operation} overflows '{type}' during compiler execution",
    [note_evaluation]>;
def err_eval_zero_divisor : Error<
    "zero divisor in integer '{operator}' during compiler execution",
    [note_evaluation]>;
def err_eval_shift : Error<
    "shift count {count} is invalid for a {width}-bit operand",
    [note_evaluation]>;
def err_eval_null_call : Error<
    "cannot call a null {kind} function value",
    [note_evaluation]>;
def err_eval_call_type : Error<
    "call through '{actual}' is incompatible with '{original}'",
    [note_source, note_evaluation]>;
def err_eval_call_depth : Error<
    "entering '{callee}' would exceed 512 active HUC calls",
    [note_evaluation, note_frames]>;
def err_eval_limit : Error<
    "compiler {resource} limit of {limit} exceeded",
    [note_evaluation, note_specialization]>;
}

// Storage in the evaluator
let Phase = "Evaluator" in {
def err_eval_null : Error<
    "cannot {operation} through a null pointer",
    [note_evaluation]>;
def err_eval_dangling : Error<
    "cannot {operation} through a pointer to expired storage",
    [note_ended, note_source, note_evaluation]>;
def err_eval_bounds : Error<
    "{operation} at index {index} exceeds the bounds of {object}",
    [note_source, note_evaluation]>;
def err_eval_slot_size : Error<
    "'{type}' does not fit at offset {offset} in '{slot}'",
    [note_capacity, note_storage, note_evaluation]>;
def err_eval_alignment : Error<
    "address at offset {offset} is misaligned for '{type}'",
    [note_alignment, note_storage, note_evaluation]>;
def err_eval_access : Error<
    "cannot {operation} '{place}' through '{type}'",
    [note_source, note_evaluation]>;
def err_eval_unwritten : Error<
    "read of unwritten '{place}'",
    [note_declaration, note_evaluation]>;
def err_eval_inactive : Error<
    "cannot {operation} '{place}' because it has no live value",
    [note_moved, note_ended, note_evaluation]>;
def err_eval_empty_drop : Error<
    "cannot destroy '{place}' because its slot is empty",
    [note_moved, note_ended, note_cleanup, note_active_flag, note_evaluation]>;
def err_eval_incomplete : Error<
    "cannot {operation} '{object}' while '{part}' is unbuilt",
    [note_declaration, note_moved, note_evaluation]>;
def err_eval_derived_object : Error<
    "'{object}' no longer holds a whole '{type}' after rebuilding its base",
    [note_source, note_evaluation]>;
def err_eval_payload : Error<
    "cannot relocate '{owner}' with a live non-relocatable '{type}' payload",
    [note_declaration, note_evaluation]>;
def err_eval_overlap : Error<
    "'{operation}' uses overlapping source and destination slots",
    [note_source, note_evaluation]>;
def err_eval_handover : Error<
    "pointer predates the handover of '{object}'",
    [note_source, note_ended, note_evaluation]>;
def err_eval_result_access : Error<
    "cannot {operation} the reserved result of '{callee}' through this path",
    [note_result, note_source, note_evaluation]>;
def err_eval_result_empty : Error<
    "'{callee}' has no live result at {boundary}",
    [note_ended, note_evaluation]>;
def err_eval_deallocate : Error<
    "deallocation does not match the original allocation of '{type}'",
    [note_allocation, note_ended, note_evaluation]>;
def err_eval_live_slot : Error<
    "cannot deallocate storage while element {index} contains a live Advanced value",
    [note_allocation, note_evaluation]>;
def err_eval_leak : Error<
    "allocation of {count} elements of '{type}' is still live at {boundary}",
    [note_allocation, note_evaluation]>;
def err_eval_base_stride : Error<
    "cannot step a '{base}*' through an array of '{derived}'",
    [note_source, note_evaluation]>;
}

// Phase and module boundaries
let Phase = "Staging" in {
def err_phase_keyword : Error<
    "unsupported staging keyword '{token}'">;
def err_phase_import : Error<
    "'{module}' is unavailable for {use} through this import",
    [note_import]>;
def err_builtin_import : Error<
    "module '{module}' is built in and needs no import">;
def err_huc0_import : Error<
    "module '{module}' needs '{required}', but only '{found}' exists",
    [note_import]>;
def err_namespace_owner : Error<
    "'{module}' belongs to a different source file",
    [note_import]>;
def err_deferred_delimiter : Error<
    "cannot find the closing delimiter of this deferred {construct}",
    [note_source]>;
def err_phase_condition : Error<
    "'{construct}' requires a compiler-known boolean",
    [note_declaration]>;
def err_phase_context : Error<
    "'{item}' cannot appear in the selected {context}",
    [note_insertion]>;
def err_preparation_value : Error<
    "'{name}' has no value while this body is being prepared",
    [note_declaration, note_specialization]>;
def err_phase_escape : Error<
    "compiler-only '{item}' cannot appear in printed HUC0",
    [note_declaration, note_specialization]>;
def err_materialize : Error<
    "cannot write compiler value of type '{type}' as runtime source",
    [note_source]>;
def err_phase_item : Error<
    "standalone '@' item must produce void or never, found '{type}'">;
def err_phase_assignment : Error<
    "'{target}' is not writable compiler storage",
    [note_declaration]>;
def err_compiler_capture : Error<
    "'{name}' does not survive into this deferred body",
    [note_declaration, note_specialization]>;
def err_compiler_mutable : Error<
    "non-generic function cannot name mutable compiler binding '{name}'",
    [note_declaration]>;
def err_state_unavailable : Error<
    "no completed compiler state can supply '{name}'",
    [note_declaration, note_evaluation]>;
def err_state_read_only : Error<
    "cannot {operation} '{name}' through a read-only module fallback",
    [note_source, note_evaluation]>;
def err_late_private_name : Error<
    "'{name}' exists only in an earlier private preparation",
    [note_insertion, note_specialization]>;
def err_compiler_binding : Error<
    "'{operation}' cannot apply to {binding}",
    [note_declaration]>;
}

// Families and specialization
let Phase = "Staging" in {
def err_family_header : Error<
    "expected a binder declaration or a specialization pattern for '{name}'">;
def err_family_scope : Error<
    "a {kind} family cannot be declared in {scope}">;
def err_family_name : Error<
    "'{name}' cannot name both a generic family and a non-generic overload set",
    [note_declaration]>;
def err_binder : Error<
    "invalid binder '{binder}' because {reason}">;
def err_binder_kind : Error<
    "'{binder}' requires {expected}, found {actual}",
    [note_declaration]>;
def err_binder_deduction : Error<
    "cannot deduce '{binder}' for '{family}'",
    [note_declaration, note_candidate]>;
def err_phase_arguments : Error<
    "invalid angle arguments for '{family}' because {reason}",
    [note_declaration]>;
def err_list_use : Error<
    "cannot use '{name}' as {role}",
    [note_declaration, note_insertion]>;
def err_list_index : Error<
    "invalid index for '{name}' because {reason}",
    [note_declaration, note_specialization]>;
def err_specialization_header : Error<
    "invalid specialization of '{family}' because {reason}",
    [note_declaration]>;
def err_specialization_owner : Error<
    "this file cannot specialize '{family}' for '{pattern}'",
    [note_declaration]>;
def err_specialization_overlap : Error<
    "specializations of '{family}' overlap at '{pattern}'",
    [note_candidate, note_import]>;
def err_ambiguous_specialization : Error<
    "no unique most-specific specialization of '{request}'",
    [note_candidate, note_specialization]>;
def err_late_specialization : Error<
    "new specialization would change the earlier selection for '{request}'",
    [note_specialization, note_declaration]>;
def err_generic_impl : Error<
    "'impl' for '{family}' does not match a declared family header",
    [note_declaration]>;
def err_late_impl : Error<
    "'impl' appears after preparation of '{type}' began",
    [note_specialization]>;
def err_generic_let_header : Error<
    "generic variable '{name}' needs a plain header and a selection block">;
def err_generic_let_result : Error<
    "selection of '{family}' must leave one runtime 'let' named '{family}'",
    [note_specialization]>;
def err_generic_let_insertion : Error<
    "cannot insert code in a generic variable selection body",
    [note_specialization]>;
def err_completion_context : Error<
    "'{operation}' requires '{type}' to be complete at this request",
    [note_declaration, note_specialization]>;
def err_early_answer : Error<
    "'{query}' returned {early} before '{type}' was complete, but the result is {actual}",
    [note_dependency, note_specialization]>;
def err_variable_cycle : Error<
    "global '{name}' depends on itself through {chain}",
    [note_dependency, note_specialization]>;
}

// Generated code and bindings
let Phase = "Staging" in {
def err_expr_type : Error<
    "expression of type '{actual}' cannot bind exactly to '{expected}'",
    [note_required_type]>;
def err_expr_value : Error<
    "'{name}' describes an expression and cannot be used as a value",
    [note_declaration, note_evaluation]>;
def err_capture_scope : Error<
    "captured '{name}' no longer names the original declaration",
    [note_declaration, note_source, note_insertion]>;
def err_expr_text : Error<
    "'meta::expr' requires a captured parameter of this builder",
    [note_declaration]>;
def err_text_argument : Error<
    "'meta::error' expects a compiler-known string literal or std::StringView">;
def err_insertion_type : Error<
    "'#' expects meta::Code, found '{type}'",
    [note_insertion]>;
def err_insertion_context : Error<
    "generated {item} cannot appear in {context}",
    [note_insertion]>;
def err_builder_header : Error<
    "invalid builder '{name}' because {reason}",
    [note_declaration]>;
def err_builder_call : Error<
    "cannot call builder '{name}' because {reason}",
    [note_declaration, note_insertion]>;
def err_builder_storage : Error<
    "cannot use '{type}' in {context}",
    [note_declaration, note_specialization]>;
def err_builder_name : Error<
    "invalid generated name because {reason}",
    [note_source, note_insertion, note_evaluation]>;
def err_block_parameter : Error<
    "invalid meta::Block parameter because {reason}",
    [note_declaration]>;
def err_block_attachment : Error<
    "invalid caller block because {reason}",
    [note_declaration, note_insertion]>;
def err_block_substitution : Error<
    "cannot substitute the caller's block because {reason}",
    [note_source, note_insertion, note_evaluation]>;
def err_generated_module_name : Error<
    "generated module path '{path}' must be canonical and visible at the " #
    "insertion site",
    [note_insertion, note_import]>;
def err_module_action : Error<
    "'{action}' can only publish declarations while preparing the program",
    [note_evaluation, note_insertion]>;
def err_module_before_recursion : Error<
    "processing 'module_before' output cannot generate more module output",
    [note_insertion]>;
def err_module_action_owner : Error<
    "a module action cannot add declarations to another module's namespace",
    [note_insertion, note_declaration]>;
def err_pending_output : Error<
    "'{name}' is not visible until the requesting declaration is complete",
    [note_insertion]>;
def err_generated_duplicate : Error<
    "generated declaration '{name}' conflicts with an earlier declaration",
    [note_declaration, note_insertion]>;
def err_generated_position : Error<
    "shared declaration '{name}' reads different values of '{intrinsic}' at " #
    "its origins",
    [note_insertion, note_source]>;
def err_generated_attributes : Error<
    "expected a comma-separated attribute list without a caller block",
    [note_insertion]>;
}

// Inference and implicit declarations
let Phase = "Staging" in {
def err_auto_context : Error<
    "'auto' is unavailable here, use a binding with an initializer or write " #
    "the type">;
def err_auto_match : Error<
    "cannot deduce '{pattern}' from '{actual}'",
    [note_required_type]>;
def err_auto_field : Error<
    "field '{field}' needs a written type without 'auto'">;
def err_array_length : Error<
    "expected a positive compiler-known usize length, found {value}",
    [note_specialization]>;
def err_phase_attribute : Error<
    "attribute '{attribute}' requires {expected} during preparation",
    [note_specialization]>;
def err_type_query : Error<
    "'{query}' cannot inspect '{type}' at this point",
    [note_declaration, note_specialization]>;
def err_type_of_context : Error<
    "'type_of' is unavailable in {position}">;
def err_type_of_operand : Error<
    "'{expression}' has no independent type for 'type_of'">;
def err_family_forward : Error<
    "invalid forward declaration for '{family}' because {reason}",
    [note_declaration]>;
def err_generic_definition : Error<
    "definition of '{name}' is unavailable at the request for " #
    "'{specialization}'",
    [note_declaration, note_specialization]>;
}

// Overloads and permissions
let Phase = "Staging" in {
def err_overload_conflict : Error<
    "'{name}' cannot be overloaded by {difference} alone",
    [note_declaration]>;
def err_virtual_family : Error<
    "virtual method '{name}' cannot be a family or overload",
    [note_declaration]>;
def err_function_selection : Error<
    "'{name}' needs a complete expected function type to select a value",
    [note_candidate]>;
def err_function_request : Error<
    "function family '{name}' needs a fully specified request here">;
def err_retained_null_call : Error<
    "substitution makes the callee of this retained call null",
    [note_specialization]>;
def err_permission_token : Error<
    "write 'mut?' with no space before '?'">;
def err_permission_family : Error<
    "'{parameter}' uses 'mut?' in a function without an angle list",
    [note_declaration]>;
def err_permission_position : Error<
    "'mut?' cannot choose a permission for {position}">;
def err_permission_source : Error<
    "'{name}' cannot supply a permission here",
    [note_declaration]>;
def err_permission_bool : Error<
    "computed permission requires a compiler-known boolean, found '{type}'">;
def err_permission_mismatch : Error<
    "'{argument}' cannot supply the permission selected by '{parameter}'",
    [note_declaration, note_required_type]>;
}

// C names and output
let Phase = "Staging" in {
def err_generated_c : Error<
    "C blocks must be written directly at module scope",
    [note_insertion]>;
def err_foreign_context : Error<
    "'{name}' would refer to a different C entity in '{module}'",
    [note_declaration, note_specialization]>;
def err_foreign_spelling : Error<
    "cannot print the inferred C type '{type}', provide a C typedef",
    [note_declaration]>;
def err_generic_export : Error<
    "cannot export '{name}' as a single C symbol",
    [note_declaration]>;
def err_package_fingerprint : Error<
    "packages '{first}' and '{second}' require different definitions of " #
    "'{dependency}'">;
}
