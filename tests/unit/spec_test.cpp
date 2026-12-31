// The specification of okir names every operation there is.
import std;
import mcpplibs.mtest;
import okbc.ir;

using namespace mcpplibs::mtest;
using namespace okbc;

UTest Spec__EveryOperationIsNamed{"Spec.EveryOperationIsNamed", tag{"ir"}, [] {
                                      const auto root =
                                          std::filesystem::path{
                                              std::source_location::current().file_name()}
                                              .parent_path()
                                              .parent_path()
                                              .parent_path();
                                      for (const auto* page : {"okir.md", "okir.zh.md"}) {
                                          std::ifstream in{root / "docs" / "spec" / page};
                                          const std::string text{std::istreambuf_iterator<char>{in},
                                                                 {}};
                                          expect(fatal(!text.empty())) << page;
                                          for (int code = 0;
                                               code < static_cast<int>(ir::Op::count_); ++code) {
                                              const auto name =
                                                  ir::name_of(static_cast<ir::Op>(code));
                                              expect(text.contains(std::format("`{}`", name)))
                                                  << page << " does not say what " << name << " is";
                                          }
                                      }
                                  }};
