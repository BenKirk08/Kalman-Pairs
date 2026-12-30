#pragma once

#include <array>
#include <cmath>
#include <stdexcept>

//small 2x2 matrix helpers-> inline as theyre so short
using Vec2 = std::array<double, 2>;
using Mat2 = std::array<std::array<double, 2>, 2>;

//multiplies 2 matrices together + returns a new 1
inline Mat2 multiply(const Mat2& matA, const Mat2& matB) 
{
	Mat2 result{}; //starts w/all 0s
	for (size_t row = 0; row < 2; row++) 
	{
		for (size_t column = 0; column < 2; column++) 
		{
			for (size_t index = 0; index < 2; index++) { //Row x column
				result[row][column] += matA[row][index] * matB[index][column];
			}
		}
	}
	return result;
}

//flips a matrix -> rows become columns
inline Mat2 transpose(const Mat2& matA) {
	return {{{matA[0][0], matA[1][0]}, {matA[0][1], matA[1][1]}}};
}

//Gets the determinant of a matrix (ad - bc)
inline double determinant(const Mat2& matA) {
	return matA[0][0] * matA[1][1] - matA[0][1] * matA[1][0];
}

//gets inverse of a matrix
inline Mat2 inverse(const Mat2& matA) {
	double detA = determinant(matA);
	
	if (std::abs(detA) < 1e-12) { //near 0 -> no inverse exists so stop here
		throw std::runtime_error("tried inverse singular matrix");
	}
	
	//swap diagonal + negate other 2, then divide by determinant 
	Mat2 result;
	result[0][0] = matA[1][1] / detA;
	
	result[0][1] = -matA[0][1] / detA; 
	result[1][0] = -matA[1][0] / detA;
	result[1][1] = matA[0][0] / detA;
	return result;
} 

//gets both eigenvalues w/quadratic formula -> larger 1 first
inline Vec2 eigenvalues(const Mat2& matA) {
	double detA = determinant(matA);
	double trace = matA[0][0] + matA[1][1];
	double discriminant = trace * trace - 4.0 * detA; //b^2 - 4ac
	
	if (discriminant < 0) { //rounding can leave it just below 0
		discriminant = 0;
	}

	double root = std::sqrt(discriminant);
	return {(trace + root) / 2.0, (trace - root) / 2.0};
}

