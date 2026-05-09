// Copyright 2024 Google LLC
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//      https://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include "tools/proto_to_predicate.h"

#include <memory>
#include <string>
#include <vector>

#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "common/ast.h"
#include "common/ast_proto.h"
#include "compiler/compiler.h"
#include "env/config.h"
#include "env/env.h"
#include "env/env_runtime.h"
#include "env/env_std_extensions.h"
#include "env/env_yaml.h"
#include "env/runtime_std_extensions.h"
#include "eval/testutil/test_message.pb.h"
#include "extensions/protobuf/value.h"
#include "internal/status_macros.h"
#include "internal/testing.h"
#include "internal/testing_descriptor_pool.h"
#include "runtime/activation.h"
#include "runtime/runtime.h"
#include "tools/cel_unparser.h"

namespace cel::tools {
namespace {

using ::absl_testing::IsOk;
using ::google::api::expr::runtime::TestMessage;

constexpr absl::string_view kEnvYaml = R"(
name: "test"
extensions:
  - name: "sets"
  - name: "two-var-comprehensions"
  - name: "bindings"
  - name: "optional"
variables:
  - name: "input"
    type: "eval.testutil.TestMessage"
)";

absl::StatusOr<std::unique_ptr<cel::Compiler>> CreateCompiler() {
  CEL_ASSIGN_OR_RETURN(cel::Config config,
                       cel::EnvConfigFromYaml(std::string(kEnvYaml)));
  cel::Env env;
  cel::RegisterStandardExtensions(env);
  env.SetConfig(config);
  env.SetDescriptorPool(cel::internal::GetSharedTestingDescriptorPool());
  return env.NewCompiler();
}

absl::StatusOr<bool> EvaluatePredicate(const cel::Ast& ast,
                                       const TestMessage& input) {
  auto descriptor_pool = cel::internal::GetSharedTestingDescriptorPool();

  CEL_ASSIGN_OR_RETURN(cel::Config config,
                       cel::EnvConfigFromYaml(std::string(kEnvYaml)));

  cel::EnvRuntime env_runtime;
  env_runtime.SetDescriptorPool(descriptor_pool);
  cel::RegisterStandardExtensions(env_runtime);
  env_runtime.SetConfig(config);

  CEL_ASSIGN_OR_RETURN(std::unique_ptr<cel::Runtime> runtime,
                       env_runtime.NewRuntime());
  CEL_ASSIGN_OR_RETURN(std::unique_ptr<cel::Program> program,
                       runtime->CreateProgram(std::make_unique<cel::Ast>(ast)));

  google::protobuf::Arena arena;
  cel::Activation activation;
  CEL_ASSIGN_OR_RETURN(
      cel::Value val, cel::extensions::ProtoMessageToValue(
                          input, descriptor_pool.get(),
                          google::protobuf::MessageFactory::generated_factory(), &arena));
  activation.InsertOrAssignValue("input", val);

  CEL_ASSIGN_OR_RETURN(cel::Value result,
                       program->Evaluate(&arena, activation));
  if (!result.IsBool()) {
    return absl::InvalidArgumentError(
        "Predicate evaluate result must be a boolean value.");
  }
  return result.GetBool();
}

TEST(ProtocolBufferToPredicateAstTest, PrimitivesTest) {
  TestMessage msg;
  msg.set_int32_value(42);
  msg.set_string_value("hello");

  ASSERT_OK_AND_ASSIGN(cel::Ast ast,
                       ProtocolBufferToPredicateAst(msg, "input"));
  ASSERT_OK_AND_ASSIGN(auto compiler, CreateCompiler());

  auto result_or =
      compiler->GetTypeChecker().Check(std::make_unique<cel::Ast>(ast));
  ASSERT_THAT(result_or, IsOk());
  EXPECT_TRUE(result_or->IsValid());

  cel::expr::ParsedExpr parsed_expr;
  ASSERT_THAT(cel::AstToParsedExpr(ast, &parsed_expr), IsOk());
  ASSERT_OK_AND_ASSIGN(auto unparsed, google::api::expr::Unparse(parsed_expr));
  EXPECT_EQ(unparsed,
            "input.int32_value == 42 && input.string_value == \"hello\"");
}

TEST(ProtocolBufferToPredicateAstTest, RepeatedFieldTest) {
  TestMessage msg;
  msg.add_int32_list(1);
  msg.add_int32_list(2);

  ASSERT_OK_AND_ASSIGN(cel::Ast ast,
                       ProtocolBufferToPredicateAst(msg, "input"));
  ASSERT_OK_AND_ASSIGN(auto compiler, CreateCompiler());

  auto result_or =
      compiler->GetTypeChecker().Check(std::make_unique<cel::Ast>(ast));
  ASSERT_THAT(result_or, IsOk());
  EXPECT_TRUE(result_or->IsValid());

  cel::expr::ParsedExpr parsed_expr;
  ASSERT_THAT(cel::AstToParsedExpr(ast, &parsed_expr), IsOk());
  ASSERT_OK_AND_ASSIGN(auto unparsed, google::api::expr::Unparse(parsed_expr));
  EXPECT_EQ(unparsed, "sets.contains(input.int32_list, [1, 2])");
}

TEST(ProtocolBufferToPredicateAstTest, MapFieldTest) {
  TestMessage msg;
  auto& map = *msg.mutable_string_int32_map();
  map["foo"] = 1;
  map["bar"] = 2;

  ASSERT_OK_AND_ASSIGN(cel::Ast ast,
                       ProtocolBufferToPredicateAst(msg, "input"));
  ASSERT_OK_AND_ASSIGN(auto compiler, CreateCompiler());

  auto result_or =
      compiler->GetTypeChecker().Check(std::make_unique<cel::Ast>(ast));
  ASSERT_THAT(result_or, IsOk());
  EXPECT_TRUE(result_or->IsValid());

  cel::expr::ParsedExpr parsed_expr;
  ASSERT_THAT(cel::AstToParsedExpr(ast, &parsed_expr), IsOk());
  ASSERT_OK_AND_ASSIGN(auto unparsed, google::api::expr::Unparse(parsed_expr));
  EXPECT_THAT(
      unparsed,
      testing::AnyOf(
          testing::Eq("cel.bind(map_val, input.string_int32_map, "
                      "{\"bar\": 2, \"foo\": 1}.all(k, v, "
                      "map_val[?k].optMap(val, val == v).orValue(false)))"),
          testing::Eq("cel.bind(map_val, input.string_int32_map, "
                      "{\"foo\": 1, \"bar\": 2}.all(k, v, "
                      "map_val[?k].optMap(val, val == v).orValue(false)))")));
}

TEST(ProtocolBufferToPredicateAstTest, MultipleMessagesTest) {
  TestMessage msg1;
  msg1.set_int32_value(42);

  TestMessage msg2;
  msg2.set_int32_value(41);
  msg2.set_string_value("hello");

  std::vector<const ::google::protobuf::Message*> messages = {&msg1, &msg2};

  ASSERT_OK_AND_ASSIGN(auto ast, ProtocolBufferToPredicateAst(
                                     absl::MakeSpan(messages), "input"));

  cel::expr::ParsedExpr parsed_expr;
  ASSERT_THAT(cel::AstToParsedExpr(ast, &parsed_expr), IsOk());
  ASSERT_OK_AND_ASSIGN(auto unparsed, google::api::expr::Unparse(parsed_expr));
  EXPECT_EQ(unparsed,
            "input.int32_value == 42 || input.int32_value == 41 && "
            "input.string_value == \"hello\"");
}

TEST(ProtocolBufferToPredicateAstTest, ListFieldEvalTest) {
  // Expected template proto: list has exactly [1, 2].
  TestMessage expected_msg;
  expected_msg.add_int32_list(1);
  expected_msg.add_int32_list(2);

  ASSERT_OK_AND_ASSIGN(cel::Ast ast,
                       ProtocolBufferToPredicateAst(expected_msg, "input"));

  // Positive case: input list satisfies sets.contains criteria.
  {
    TestMessage input;
    input.add_int32_list(1);
    input.add_int32_list(2);

    ASSERT_OK_AND_ASSIGN(bool eval_result, EvaluatePredicate(ast, input));
    EXPECT_TRUE(eval_result);
  }

  // Negative case: input list does not satisfy criteria (subset mismatch).
  {
    TestMessage input;
    input.add_int32_list(1);
    input.add_int32_list(3);

    ASSERT_OK_AND_ASSIGN(bool eval_result, EvaluatePredicate(ast, input));
    EXPECT_FALSE(eval_result);
  }
}

TEST(ProtocolBufferToPredicateAstTest, MapFieldEvalTest) {
  // Expected template proto: map has exactly {"bar": 2, "foo": 1}.
  TestMessage expected_msg;
  auto& expected_map = *expected_msg.mutable_string_int32_map();
  expected_map["foo"] = 1;
  expected_map["bar"] = 2;

  ASSERT_OK_AND_ASSIGN(cel::Ast ast,
                       ProtocolBufferToPredicateAst(expected_msg, "input"));

  // Positive case: input map satisfies expected key-value checks.
  {
    TestMessage input;
    auto& map = *input.mutable_string_int32_map();
    map["foo"] = 1;
    map["bar"] = 2;

    ASSERT_OK_AND_ASSIGN(bool eval_result, EvaluatePredicate(ast, input));
    EXPECT_TRUE(eval_result);
  }

  // Negative case: input map has same keys but incorrect value.
  {
    TestMessage input;
    auto& map = *input.mutable_string_int32_map();
    map["foo"] = 1;
    map["bar"] = 3;  // Should be 2

    ASSERT_OK_AND_ASSIGN(bool eval_result, EvaluatePredicate(ast, input));
    EXPECT_FALSE(eval_result);
  }

  // Negative case: input map is missing one expected key.
  {
    TestMessage input;
    auto& map = *input.mutable_string_int32_map();
    map["foo"] = 1;

    ASSERT_OK_AND_ASSIGN(bool eval_result, EvaluatePredicate(ast, input));
    EXPECT_FALSE(eval_result);
  }
}

}  // namespace
}  // namespace cel::tools
