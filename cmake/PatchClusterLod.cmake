# Kopia meshoptimizer/demo/clusterlod.h z hakiem wlasnego upraszczania wybranych trojkatow (kaputengin 1.9: liscie
# i igly drzew geometrycznych - decymacja z zachowaniem powierzchni zamiast zwijania krawedzi, zob.
# engine/src/geometry/ClusterMesh.cpp). Wejscie: CLUSTERLOD_SOURCE, wyjscie: CLUSTERLOD_DESTINATION.

file(READ "${CLUSTERLOD_SOURCE}" text)

function(kaput_patch from to)
    string(FIND "${text}" "${from}" at)
    if(at EQUAL -1)
        message(FATAL_ERROR "clusterlod.h: nie znaleziono fragmentu do podmiany:\n${from}")
    endif()
    string(REPLACE "${from}" "${to}" patched "${text}")
    set(text "${patched}" PARENT_SCOPE)
endfunction()

# 1. Pola konfiguracji: hak wlasnego upraszczania (zerowane w clodDefaultConfig przez `= {}`).
kaput_patch("	bool optimize_clusters;
	int optimize_clusters_level;
};"
"	bool optimize_clusters;
	int optimize_clusters_level;

	// kaputengin: custom simplification of selected triangles (e.g. foliage). Called for every group with merged
	// indices; writes simplified custom triangles to custom_out (returns their index count) and the remaining
	// (regular) triangles to regular_out / *regular_count; sets *error for the custom part. depth = DAG level.
	void* custom_context;
	size_t (*custom_simplify)(void* context, int depth, const unsigned int* indices, size_t index_count,
	                          unsigned int* custom_out, unsigned int* regular_out, size_t* regular_count, float* error);
};")

# 2. Zwykle upraszczanie pod nowa nazwa + opakowanie dzielace grupe na czesc wlasna i zwykla.
kaput_patch("static void simplify(std::vector<unsigned int>& lod, const clodConfig& config, const clodMesh& mesh, const std::vector<unsigned int>& indices, const std::vector<unsigned char>& locks, size_t target_count, float* error)
{"
"static void simplifyRegular(std::vector<unsigned int>& lod, const clodConfig& config, const clodMesh& mesh, const std::vector<unsigned int>& indices, const std::vector<unsigned char>& locks, size_t target_count, float* error);

static void simplify(std::vector<unsigned int>& lod, const clodConfig& config, const clodMesh& mesh, const std::vector<unsigned int>& indices, const std::vector<unsigned char>& locks, size_t target_count, float* error, int depth)
{
	if (config.custom_simplify && !indices.empty())
	{
		std::vector<unsigned int> custom(indices.size()), regular(indices.size());
		size_t regular_count = 0;
		float custom_error = 0.f;
		size_t custom_count = config.custom_simplify(config.custom_context, depth, indices.data(), indices.size(), custom.data(), regular.data(), &regular_count, &custom_error);
		if (regular_count < indices.size())
		{
			custom.resize(custom_count);
			regular.resize(regular_count);
			lod.clear();
			float regular_error = 0.f;
			if (!regular.empty())
			{
				size_t regular_target = size_t(double(regular_count / 3) * double(target_count) / double(indices.size())) * 3;
				simplifyRegular(lod, config, mesh, regular, locks, regular_target, &regular_error);
			}
			lod.insert(lod.end(), custom.begin(), custom.end());
			if (lod.empty())
				lod.assign(indices.begin(), indices.begin() + 3);
			*error = std::max(regular_error, custom_error);
			return;
		}
	}
	simplifyRegular(lod, config, mesh, indices, locks, target_count, error);
}

static void simplifyRegular(std::vector<unsigned int>& lod, const clodConfig& config, const clodMesh& mesh, const std::vector<unsigned int>& indices, const std::vector<unsigned char>& locks, size_t target_count, float* error)
{")

kaput_patch("			simplify(simplified, config, mesh, merged, locks, target_size, &error);"
            "			simplify(simplified, config, mesh, merged, locks, target_size, &error, depth);")

file(WRITE "${CLUSTERLOD_DESTINATION}.tmp" "${text}")
file(COPY_FILE "${CLUSTERLOD_DESTINATION}.tmp" "${CLUSTERLOD_DESTINATION}" ONLY_IF_DIFFERENT)
file(REMOVE "${CLUSTERLOD_DESTINATION}.tmp")
