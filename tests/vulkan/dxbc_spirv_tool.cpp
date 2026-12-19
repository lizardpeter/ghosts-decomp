// tests/vulkan/dxbc_spirv_tool.cpp: runs the shader compiler (enhanced/gfx_vk/dxbc_spirv.cpp) on DXBC files, for
// tests/vulkan/test_shaders.py. Host build.
//
//   dxbc_spirv_tool [--flush-denorms] <out-dir> <shader.dxbc>...   writes <out-dir>/<name>.spv and one line per
//   shader on stdout:
//   ok <name> <stage> <words> | error <name> <token> <message>
#include "enhanced/gfx_vk/dxbc_spirv.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

int main(int argc, char **argv)
{
	// --flush-denorms: as the renderer converts for a device with shaderDenormFlushToZeroFloat32
	uint32_t flags = 0;
	if (argc > 1 && !strcmp(argv[1], "--flush-denorms"))
	{
		flags = gfxvk::SHADER_FLAG_FLUSH_DENORMS;
		++argv;
		--argc;
	}
	if (argc < 3)
		return 2;
	std::vector<uint8_t> memory(16u << 20);
	const gfxvk::ShaderBindings bindings = {0, 0, 1, 0, 1, 32, 1, 64, 0, 0, flags};
	int failures = 0;
	for (int i = 2; i < argc; ++i)
	{
		std::string path = argv[i];
		FILE *f = fopen(path.c_str(), "rb");
		if (!f)
			return 2;
		std::vector<uint8_t> data;
		uint8_t buffer[65536];
		for (size_t n; (n = fread(buffer, 1, sizeof(buffer), f)) > 0;)
			data.insert(data.end(), buffer, buffer + n);
		fclose(f);
		std::string name = path.substr(path.find_last_of('/') + 1);
		name = name.substr(0, name.find_last_of('.'));
		gfxvk::Arena arena = {memory.data(), memory.size(), 0};
		gfxvk::ShaderResult result;
		if (!gfxvk::DxbcToSpirv(data.data(), data.size(), bindings, arena, result))
		{
			printf("error %s %u %s\n", name.c_str(), result.errorToken, result.error);
			++failures;
			continue;
		}
		const std::string out = std::string(argv[1]) + "/" + name + ".spv";
		FILE *o = fopen(out.c_str(), "wb");
		if (!o || fwrite(result.words, 4, result.wordCount, o) != result.wordCount)
			return 2;
		fclose(o);
		static const char *const stages[] = {"vs", "ps", "hs", "ds", "cs"};
		printf("ok %s %s %u\n", name.c_str(), stages[result.info.stage], result.wordCount);
	}
	return failures ? 1 : 0;
}
