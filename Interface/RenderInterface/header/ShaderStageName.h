#pragma once
#include "Common.h"
#include <string>
#include <stdexcept>

namespace graphics_backend
{
	inline std::string ShaderStageName(ECompileShaderType stage)
	{
		using enum ECompileShaderType;
		switch (stage)
		{
		case eVert: return "vertex";
		case eTessCtr: return "hull";
		case eTessEvl: return "domain";
		case eGeom: return "geometry";
		case eFrag: return "fragment";
		case eComp: return "compute";
		case eMesh: return "mesh";
		case eRaygen: return "rayGeneration";
		case eAnyhit: return "anyHit";
		case eClosehit: return "closestHit";
		case eMiss: return "miss";
		case eIntersect: return "intersection";
		case eCallable: return "callable";
		case eTask: case eAmplification: return "amplification";
		default: throw std::runtime_error("Invalid shader program stage");
		}
	}
}
